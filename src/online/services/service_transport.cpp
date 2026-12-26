// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The calls of one sign-in (online/services/services.h): each goes to the port the sign-in was given for its service,
// from a local port of its own and a random initial sequence number, on the sign-in's association; the packets the
// association brings are sorted by their ports to the call they belong to.

#include "online/services/services.h"

#include <algorithm>
#include "online/byte_fields.h"

namespace xodk::online::services {

ServiceTransport::ServiceTransport(logon::Logon *logon, logon::Environment *environment) : logon(logon), environment(environment)
{
    logon->SetPacketHandler(this);
}

ServiceTransport::~ServiceTransport()
{
    for (Call *call : calls) {
        if (call != nullptr)
            call->Cancel();
    }
    logon->SetPacketHandler(nullptr);
}

CallResult ServiceTransport::StartCall(Call *call, uint32_t serviceId, std::string_view path, std::span<const std::byte> body,
                                       std::span<std::byte> replyBuffer, Milliseconds now)
{
    currentTime = now;
    logon::ServiceInfo service = logon->GetService(serviceId);
    if (!logon->HasAssociation() || service.state != logon::ServiceState::GRANTED || !service.reachable)
        return CallResult::SERVICE_UNAVAILABLE;
    auto slot = std::find(calls.begin(), calls.end(), call);
    if (slot == calls.end())
        slot = std::find(calls.begin(), calls.end(), nullptr);
    if (slot == calls.end())
        return CallResult::TOO_MANY_CALLS;

    // The next port that no call still uses; a segment of an earlier call's connection then never reaches this one.
    uint16_t portCount = static_cast<uint16_t>(LAST_LOCAL_PORT - FIRST_LOCAL_PORT + 1);
    CallSettings settings;
    for (uint16_t tried = 0; tried < portCount && settings.localPort == 0; tried++) {
        uint16_t candidate = nextLocalPort;
        nextLocalPort = nextLocalPort == LAST_LOCAL_PORT ? FIRST_LOCAL_PORT : static_cast<uint16_t>(nextLocalPort + 1);
        bool used = std::ranges::any_of(calls, [candidate](const Call *other) {
            return other != nullptr && other->GetActivePort() == candidate;
        });
        if (!used)
            settings.localPort = candidate;
    }
    if (settings.localPort == 0)
        return CallResult::TOO_MANY_CALLS;
    std::array<std::byte, sizeof(uint32_t)> random;
    environment->FillRandom(random);
    settings.initialSequenceNumber = ReadLittleEndian<uint32_t>(random, 0);

    CallTarget target;
    target.serviceId = serviceId;
    target.port = service.port;
    target.path = path;
    CallResult started = call->Start(this, target, settings, body, replyBuffer, currentTime);
    if (started == CallResult::RUNNING)
        *slot = call;
    return started;
}

void ServiceTransport::Release(Call *call)
{
    call->Cancel();
    std::replace(calls.begin(), calls.end(), call, static_cast<Call *>(nullptr));
}

void ServiceTransport::Update(Milliseconds now)
{
    currentTime = now;
    for (Call *&call : calls) {
        if (call == nullptr)
            continue;
        // A call whose reply has come stays until its connection has closed.
        if (call->Update(now) != CallResult::RUNNING && call->IsIdle())
            call = nullptr;
    }
}

void ServiceTransport::SetControlHandler(logon::PacketHandler *handler)
{
    controlHandler = handler;
}

size_t ServiceTransport::GetActiveCallCount() const
{
    return static_cast<size_t>(std::count_if(calls.begin(), calls.end(), [](const Call *call) {
        return call != nullptr;
    }));
}

void ServiceTransport::HandlePacket(const gateway::OpenedPacket &packet)
{
    for (Call *call : calls) {
        if (call != nullptr && call->HandlePacket(packet.content, currentTime))
            return;
    }
    if (controlHandler != nullptr)
        controlHandler->HandlePacket(packet);
}

gateway::Result ServiceTransport::SendPacket(const gateway::PacketContent &content)
{
    return logon->SendPacket(content);
}

}  // namespace xodk::online::services
