// 用有依赖和无依赖的系统组合验证并行阶段与执行顺序。
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "v2/ecs/ecs_world.h"
#include "v2/ecs/parallel_system_executor.h"

namespace v2::ecs {
namespace {

// ─── 测试系统辅助器 ───────────────────────────────────────────────

// 系统可以记录运行时，并可选择地睡眠。
class TestSystem : public System {
  public:
    explicit TestSystem(std::string id, std::chrono::milliseconds sleep_duration = {})
        : id_(std::move(id)), sleep_duration_(sleep_duration) {}

    void run(World& world, const FrameContext& ctx) override {
        (void)world;
        (void)ctx;
        ran_ = true;
        {
            std::lock_guard lock(run_order_mutex_);
            run_order_.push_back(id_);
        }
        if (sleep_duration_.count() > 0) {
            std::this_thread::sleep_for(sleep_duration_);
        }
    }

    [[nodiscard]] bool has_run() const noexcept {
        return ran_;
    }
    [[nodiscard]] const std::string& id() const noexcept {
        return id_;
    }

    // 在系统中共享运行顺序列表。
    static std::vector<std::string> run_order_;
    static std::mutex run_order_mutex_;
    static void reset_run_order() {
        run_order_.clear();
    }

  private:
    std::string id_;
    std::chrono::milliseconds sleep_duration_;
    bool ran_ = false;
};

class ThrowingSystem final : public System {
  public:
    explicit ThrowingSystem(bool standard_exception) : standard_exception_(standard_exception) {}

    void run(World&, const FrameContext&) override {
        if (standard_exception_) {
            throw std::runtime_error("injected system failure");
        }
        throw 42;
    }

  private:
    bool standard_exception_;
};

class NestedParallelSystem final : public System {
  public:
    void run(World& world, const FrameContext& ctx) override {
        ParallelSystemExecutor nested;
        nested.add_system(std::make_unique<TestSystem>("nested_a"),
                          SystemMetadata{.name = "nested_a"});
        nested.add_system(std::make_unique<TestSystem>("nested_b"),
                          SystemMetadata{.name = "nested_b"});
        executed_ = nested.execute_all(world, ctx);
    }

    [[nodiscard]] std::size_t executed() const noexcept {
        return executed_;
    }

  private:
    std::size_t executed_ = 0;
};

std::vector<std::string> TestSystem::run_order_;
std::mutex TestSystem::run_order_mutex_;

// ─── 试验1:两个独立系统并行运行 ───────────────────
// 验证整个墙钟时间比顺序执行小。

TEST(ParallelSystemExecutorTest, IndependentSystemsRunInParallel) {
    TestSystem::reset_run_order();

    ParallelSystemExecutor executor;

    executor.add_system(std::make_unique<TestSystem>("slow_a", std::chrono::milliseconds(200)),
                        SystemMetadata{.name = "slow_a"});

    executor.add_system(std::make_unique<TestSystem>("slow_b", std::chrono::milliseconds(200)),
                        SystemMetadata{.name = "slow_b"});

    SimpleWorld world;
    FrameContext ctx;

    auto start = std::chrono::steady_clock::now();
    auto count = executor.execute_all(world, ctx);
    auto elapsed = std::chrono::steady_clock::now() - start;

    EXPECT_EQ(count, 2U);

    // 运行并行的两个200ms 系统总共需要<300ms.
    // (序列需要400ms)
    auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
    EXPECT_LT(elapsed_ms, 300) << "Parallel execution of two 200ms systems "
                                  "should complete in under 300ms";
}

// ─── 测试2:有依赖的系统按正确顺序执行 ────────

TEST(ParallelSystemExecutorTest, DependentSystemsRunInOrder) {
    TestSystem::reset_run_order();

    ParallelSystemExecutor executor;

    // 系统"b"取决于 "a",系统"c"取决于 "b".
    executor.add_system(std::make_unique<TestSystem>("a"), SystemMetadata{.name = "a"});

    executor.add_system(std::make_unique<TestSystem>("b"),
                        SystemMetadata{.name = "b", .dependencies = {"a"}});

    executor.add_system(std::make_unique<TestSystem>("c"),
                        SystemMetadata{.name = "c", .dependencies = {"b"}});

    SimpleWorld world;
    FrameContext ctx;

    executor.execute_all(world, ctx);

    // 检查执行顺序：a,然后 b,然后 c.
    ASSERT_EQ(TestSystem::run_order_.size(), 3U);
    EXPECT_EQ(TestSystem::run_order_[0], "a");
    EXPECT_EQ(TestSystem::run_order_[1], "b");
    EXPECT_EQ(TestSystem::run_order_[2], "c");
}

// ─── 测试 3：空系统列表也能正常处理 ─────────────────────────

TEST(ParallelSystemExecutorTest, EmptyListDoesNotCrash) {
    ParallelSystemExecutor executor;

    SimpleWorld world;
    FrameContext ctx;

    EXPECT_NO_THROW({
        auto count = executor.execute_all(world, ctx);
        EXPECT_EQ(count, 0U);
    });
}

// ─── 测试4:混合依赖和独立系统 ────────────────
// 系统 a1,a2 是独立的，但两者都先于 b.

TEST(ParallelSystemExecutorTest, MixedDependencies) {
    TestSystem::reset_run_order();

    ParallelSystemExecutor executor;

    executor.add_system(std::make_unique<TestSystem>("a2"), SystemMetadata{.name = "a2"});

    executor.add_system(std::make_unique<TestSystem>("b"),
                        SystemMetadata{.name = "b", .dependencies = {"a1", "a2"}});

    executor.add_system(std::make_unique<TestSystem>("a1"), SystemMetadata{.name = "a1"});

    SimpleWorld world;
    FrameContext ctx;

    executor.execute_all(world, ctx);

    // A1 和 a2 都必须先于 b.
    ASSERT_EQ(TestSystem::run_order_.size(), 3U);
    auto pos_a1 = std::distance(
        TestSystem::run_order_.begin(),
        std::find(TestSystem::run_order_.begin(), TestSystem::run_order_.end(), "a1"));
    auto pos_a2 = std::distance(
        TestSystem::run_order_.begin(),
        std::find(TestSystem::run_order_.begin(), TestSystem::run_order_.end(), "a2"));
    auto pos_b =
        std::distance(TestSystem::run_order_.begin(),
                      std::find(TestSystem::run_order_.begin(), TestSystem::run_order_.end(), "b"));

    EXPECT_LT(pos_a1, pos_b);
    EXPECT_LT(pos_a2, pos_b);
}

// ─── 测试5:序列执行器兼容性 ─────────────────────────

TEST(ParallelSystemExecutorTest, SequentialExecutorBaseline) {
    TestSystem::reset_run_order();

    SequentialSystemExecutor executor;
    executor.add_system(std::make_unique<TestSystem>("seq1"), SystemMetadata{.name = "seq1"});
    executor.add_system(std::make_unique<TestSystem>("seq2"), SystemMetadata{.name = "seq2"});

    SimpleWorld world;
    FrameContext ctx;

    auto count = executor.execute_all(world, ctx);
    EXPECT_EQ(count, 2U);

    ASSERT_EQ(TestSystem::run_order_.size(), 2U);
    EXPECT_EQ(TestSystem::run_order_[0], "seq1");
    EXPECT_EQ(TestSystem::run_order_[1], "seq2");
}

// ─── 测试 6：能安全处理依赖环 ───────────────────────────────

TEST(ParallelSystemExecutorTest, CycleDoesNotCrash) {
    TestSystem::reset_run_order();

    ParallelSystemExecutor executor;

    // a 取决于 b,b 取决于 a →周期。
    executor.add_system(std::make_unique<TestSystem>("a"),
                        SystemMetadata{.name = "a", .dependencies = {"b"}});

    executor.add_system(std::make_unique<TestSystem>("b"),
                        SystemMetadata{.name = "b", .dependencies = {"a"}});

    SimpleWorld world;
    FrameContext ctx;

    EXPECT_NO_THROW({
        auto count = executor.execute_all(world, ctx);
        // 两种系统仍然应该执行 (循环倒退).
        EXPECT_EQ(count, 2U);
    });
}

TEST(ParallelSystemExecutorTest, DependencyOrderIsStableAcrossFrames) {
    ParallelSystemExecutor executor;
    executor.add_system(std::make_unique<TestSystem>("a"), SystemMetadata{.name = "a"});
    executor.add_system(std::make_unique<TestSystem>("b"),
                        SystemMetadata{.name = "b", .dependencies = {"a"}});
    executor.add_system(std::make_unique<TestSystem>("c"),
                        SystemMetadata{.name = "c", .dependencies = {"b"}});

    SimpleWorld world;
    FrameContext ctx;
    for (std::size_t frame = 0; frame < 100; ++frame) {
        TestSystem::reset_run_order();
        EXPECT_EQ(executor.execute_all(world, ctx), 3U);
        EXPECT_EQ(TestSystem::run_order_, (std::vector<std::string>{"a", "b", "c"}));
    }
}

TEST(ParallelSystemExecutorTest, PersistentPoolDoesNotLoseCompletionWakeups) {
    ParallelSystemExecutor executor;
    executor.add_system(std::make_unique<TestSystem>("first"), SystemMetadata{.name = "first"});
    executor.add_system(std::make_unique<TestSystem>("second"), SystemMetadata{.name = "second"});
    executor.rebuild_stages();

    SimpleWorld world;
    FrameContext ctx;
    for (std::size_t frame = 0; frame < 10'000; ++frame) {
        ASSERT_EQ(executor.execute_all(world, ctx), 2U);
    }
}

TEST(ParallelSystemExecutorTest, NestedExecutionFromWorkerCannotExhaustPool) {
    ParallelSystemExecutor executor;
    auto nested = std::make_unique<NestedParallelSystem>();
    auto* nested_ptr = nested.get();
    executor.add_system(std::make_unique<TestSystem>("caller"), SystemMetadata{.name = "caller"});
    executor.add_system(std::move(nested), SystemMetadata{.name = "nested"});

    SimpleWorld world;
    FrameContext ctx;
    EXPECT_EQ(executor.execute_all(world, ctx), 2U);
    EXPECT_EQ(nested_ptr->executed(), 2U);
}

TEST(ParallelSystemExecutorTest, ExceptionsDoNotSkipFollowingStages) {
    ParallelSystemExecutor executor;
    executor.add_system(std::make_unique<ThrowingSystem>(true),
                        SystemMetadata{.name = "standard_failure"});
    executor.add_system(std::make_unique<ThrowingSystem>(false),
                        SystemMetadata{.name = "unknown_failure"});
    executor.add_system(std::make_unique<TestSystem>("after_failures"),
                        SystemMetadata{
                            .name = "after_failures",
                            .dependencies = {"standard_failure", "unknown_failure"},
                        });

    TestSystem::reset_run_order();
    SimpleWorld world;
    FrameContext ctx;
    EXPECT_NO_THROW(EXPECT_EQ(executor.execute_all(world, ctx), 3U));
    EXPECT_EQ(TestSystem::run_order_, (std::vector<std::string>{"after_failures"}));
}

TEST(ParallelSystemExecutorTest, CycleFallbackIsReusableAcrossFrames) {
    ParallelSystemExecutor executor;
    executor.add_system(std::make_unique<TestSystem>("a"),
                        SystemMetadata{.name = "a", .dependencies = {"b"}});
    executor.add_system(std::make_unique<TestSystem>("b"),
                        SystemMetadata{.name = "b", .dependencies = {"a"}});

    SimpleWorld world;
    FrameContext ctx;
    for (std::size_t frame = 0; frame < 20; ++frame) {
        TestSystem::reset_run_order();
        EXPECT_EQ(executor.execute_all(world, ctx), 2U);
        EXPECT_EQ(TestSystem::run_order_.size(), 2U);
        EXPECT_NE(std::find(TestSystem::run_order_.begin(), TestSystem::run_order_.end(), "a"),
                  TestSystem::run_order_.end());
        EXPECT_NE(std::find(TestSystem::run_order_.begin(), TestSystem::run_order_.end(), "b"),
                  TestSystem::run_order_.end());
    }
}

} // namespace
} // namespace v2::ecs
