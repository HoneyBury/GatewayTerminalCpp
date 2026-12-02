// 用独占目录和原子重命名保存结算，重启按序恢复待补交批次。
#include "v2/gateway/leaderboard_settlement_store.h"

#include <boost/interprocess/sync/file_lock.hpp>
#include <boost/uuid/name_generator_sha1.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <fmt/format.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <limits>
#include <map>
#include <stdexcept>

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <system_error>
#include <unistd.h>
#endif

namespace v2::gateway {
namespace {

namespace fs = std::filesystem;

constexpr auto kRecordExtension = ".pending";

void sync_path(const fs::path& path) {
#ifndef _WIN32
    const int file = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (file < 0)
        throw std::system_error(errno, std::generic_category(), path.string());
    const int result = ::fsync(file);
    const int error = errno;
    ::close(file);
    if (result < 0)
        throw std::system_error(error, std::generic_category(), path.string());
#else
    // 重命名前关闭文件，确保进程重启后仍可读取记录。
    (void)path;
#endif
}

} // namespace

class LeaderboardSettlementStore::Impl {
  public:
    explicit Impl(fs::path directory, LeaderboardSettlementLimits limits)
        : directory_(std::move(directory)), limits_(limits) {
        fs::create_directories(directory_);
        // 独占目录，防止两个网关使用相同批次序号或清理对方的待补交文件。
        const auto lock_path = (directory_ / ".lock").string();
        {
            std::ofstream lock_file(lock_path, std::ios::app);
            if (!lock_file)
                throw std::runtime_error("Cannot open settlement lock " + lock_path);
        }
        lock_ = boost::interprocess::file_lock(lock_path.c_str());
        if (!lock_.try_lock())
            throw std::runtime_error("Settlement directory is in use: " + directory_.string());
    }

    std::vector<LeaderboardSettlementBatch> load() {
        std::vector<fs::path> paths;
        for (const auto& entry : fs::directory_iterator(directory_)) {
            if (entry.path().extension() == kRecordExtension)
                paths.push_back(entry.path());
        }
        // 待补交文件名以定长序号排序。临时文件和永久拒绝记录留在原处供检查。
        std::sort(paths.begin(), paths.end());

        std::vector<LeaderboardSettlementBatch> records;
        for (const auto& path : paths) {
            try {
                std::ifstream file(path);
                if (!file)
                    throw std::runtime_error("cannot open settlement file");
                const auto document = nlohmann::json::parse(file);
                LeaderboardSettlementBatch record{
                    .sequence = document.at("sequence").get<std::uint64_t>(), .scores = {}};
                if (const auto timestamp = document.find("enqueued_at_ms");
                    timestamp != document.end()) {
                    record.enqueued_at_ms = timestamp->get<std::uint64_t>();
                } else {
                    // 旧版记录没有入队时间，使用文件的最后修改时间估算积压时长。
                    const auto modified =
                        fs::file_time_type::clock::to_sys(fs::last_write_time(path));
                    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(
                                            modified.time_since_epoch())
                                            .count();
                    record.enqueued_at_ms = millis > 0 ? static_cast<std::uint64_t>(millis) : 0;
                }
                const auto& scores = document.at("scores");
                if (document.at("version") != 1 || record.sequence <= last_sequence_ ||
                    !scores.is_array() || scores.empty() || path != record_path(record.sequence)) {
                    throw std::runtime_error("invalid settlement batch schema or sequence");
                }
                for (const auto& entry : scores) {
                    const auto& payload = entry;
                    auto key = payload.at("idempotency_key").get<std::string>();
                    auto user_id = payload.at("user_id").get<std::string>();
                    if (key.empty() || user_id.empty() || !payload.at("score").is_number_integer())
                        throw std::runtime_error("invalid settlement score entry");
                    record.scores.push_back({std::move(key), std::move(user_id), payload.dump()});
                }
                last_sequence_ = record.sequence;
                const auto size = fs::file_size(path);
                pending_sizes_.emplace(record.sequence, size);
                pending_bytes_ += size;
                records.push_back(std::move(record));
            } catch (const std::exception& error) {
                // 报出原路径并中止启动，保留记录供人工恢复。
                throw std::runtime_error(fmt::format("Cannot load settlement record {}: {}",
                                                     path.string(), error.what()));
            }
        }
        return records;
    }

    std::uint64_t append(const LeaderboardSettlementBatch& batch) {
        if (last_sequence_ == std::numeric_limits<std::uint64_t>::max())
            throw std::overflow_error("Settlement sequence exhausted");

        const auto sequence = last_sequence_ + 1;
        const auto target = record_path(sequence);
        auto payloads = nlohmann::json::array();
        for (const auto& score : batch.scores)
            payloads.push_back(nlohmann::json::parse(score.payload));

        const auto contents =
            nlohmann::json{
                {"version", 1},
                {"sequence", sequence},
                {"enqueued_at_ms", batch.enqueued_at_ms},
                {"scores", std::move(payloads)},
            }
                .dump();
        if (full() || contents.size() > limits_.bytes - pending_bytes_)
            throw std::runtime_error("Leaderboard settlement backlog limit reached");

        // 目录同步失败时目标文件可能已可见，保留序号避免覆盖该记录。
        last_sequence_ = sequence;
        pending_sizes_.emplace(sequence, contents.size());
        try {
            write_record(target, contents);
        } catch (...) {
            pending_sizes_.erase(sequence);
            throw;
        }
        pending_bytes_ += contents.size();
        return sequence;
    }

    bool full() const {
        return pending_sizes_.size() >= limits_.batches || pending_bytes_ >= limits_.bytes;
    }

    std::uint64_t pending_bytes() const {
        return pending_bytes_;
    }

    void reject(const LeaderboardSettlement& score, const std::string& reason) const {
        // 幂等键决定拒绝文件名，重启重投时仍对应同一份拒绝记录。
        const boost::uuids::name_generator_sha1 name(boost::uuids::ns::url());
        const auto target = directory_ / (boost::uuids::to_string(name(score.key)) + ".rejected");
        write_record(target, nlohmann::json{{"version", 1},
                                            {"reason", reason},
                                            {"score", nlohmann::json::parse(score.payload)}}
                                 .dump());
    }

    void complete(std::uint64_t sequence) {
        fs::remove(record_path(sequence));
        sync_path(directory_);
        if (const auto it = pending_sizes_.find(sequence); it != pending_sizes_.end()) {
            pending_bytes_ -= it->second;
            pending_sizes_.erase(it);
        }
    }

  private:
    void write_record(const fs::path& target, const std::string& contents) const {
        auto temporary = target;
        temporary += ".tmp";
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        file << contents;
        file.close();
        if (!file)
            throw std::runtime_error("Cannot write settlement record " + temporary.string());
        // 先同步内容再发布文件名。同步目录后，文件名的变更才可在断电后恢复。
        sync_path(temporary);
        fs::rename(temporary, target);
        sync_path(directory_);
    }

    fs::path record_path(std::uint64_t sequence) const {
        return directory_ / fmt::format("{:020}{}", sequence, kRecordExtension);
    }

    fs::path directory_;
    LeaderboardSettlementLimits limits_;
    std::map<std::uint64_t, std::uint64_t> pending_sizes_;
    std::uint64_t pending_bytes_ = 0;
    boost::interprocess::file_lock lock_;
    std::uint64_t last_sequence_ = 0;
};

LeaderboardSettlementStore::LeaderboardSettlementStore(std::filesystem::path directory,
                                                       LeaderboardSettlementLimits limits)
    : impl_(std::make_unique<Impl>(std::move(directory), limits)) {}

LeaderboardSettlementStore::~LeaderboardSettlementStore() = default;

std::vector<LeaderboardSettlementBatch> LeaderboardSettlementStore::load() {
    return impl_->load();
}

std::uint64_t LeaderboardSettlementStore::append(const LeaderboardSettlementBatch& batch) {
    return impl_->append(batch);
}

void LeaderboardSettlementStore::reject(const LeaderboardSettlement& score,
                                        const std::string& reason) const {
    impl_->reject(score, reason);
}

void LeaderboardSettlementStore::complete(std::uint64_t sequence) {
    impl_->complete(sequence);
}

bool LeaderboardSettlementStore::full() const {
    return impl_->full();
}

std::uint64_t LeaderboardSettlementStore::pending_bytes() const {
    return impl_->pending_bytes();
}

} // namespace v2::gateway
