#pragma once

namespace Synapse::Networking {
    enum class Message {
        Connecting,
        ConnectionFailed,
        ConnectionClosed,
        PacketException
    };
}