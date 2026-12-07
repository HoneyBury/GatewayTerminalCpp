// 本地引用直接走 Actor 运行时，远程引用先打包信封再由传输层送出。
// D2:RemoteActorRef::tell()的实施。
// 将消息传输到本地 ActorRef 或通过默认运输串行。

#include "v3/cluster/remote_actor.h"

#include <spdlog/spdlog.h>

namespace v3::cluster {
namespace {

/// RemoteActorRef用于远程传输消息的默认运输。
/// 通过 RemoteActorRef::set_default_transport()设置。
RemoteActorTransport* g_default_transport = nullptr;

} // anonymous namespace

void RemoteActorRef::set_default_transport(RemoteActorTransport* transport) {
    g_default_transport = transport;
}

void RemoteActorRef::tell(v2::actor::Message msg) const {
    if (is_local()) {
        // 在本地交付：向底层 ActorRef发送。
        if (local_ref_.is_valid()) {
            local_ref_.tell(std::move(msg));
        }
        return;
    }

    // 远程交付：串行并通过默认运输发送。
    if (!g_default_transport) {
        SPDLOG_WARN("RemoteActorRef::tell() called for remote actor {} on node '{}' "
                    "but no default transport is set. Message dropped.",
                    remote_actor_id_, node_.node_name);
        return;
    }

    auto serialized = RemoteActorTransport::serialize(msg);
    g_default_transport->send_to_node(node_, serialized);
}

} // namespace v3::cluster
