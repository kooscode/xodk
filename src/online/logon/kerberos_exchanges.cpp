// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The requests a sign-in sends to the Kerberos servers (online/logon/logon.h), one datagram each from UDP port 1257 to
// port 88 (RFC 4120 section 7.2.1): the machine account request, the AS request of each user and of the machine, and
// the TGS request. One exchange runs at a time:
//
//     the server's name is looked up once and its addresses kept; send number k goes to address k modulo their count
//     a request that gets no answer is built anew, with a new nonce and time, and sent again: six sends in all, 4 s
//         apart for the machine account and 2 s for a ticket
//     a reply counts when it answers any of the exchange's nonces; a datagram that does not decode or decrypt is
//         dropped and the wait goes on
//     an error counts only when its text is one of the nonces. "Clock skew" sets the console's clock to the server's
//         time, and it or "pre-authentication required" has the request sent again at once, twice at most; the bytes
//         an error hands out are echoed in the next AS request of the exchange

#include "online/logon/logon.h"

#include <algorithm>
#include "online/byte_fields.h"

namespace xodk::online::logon {

namespace {

// The service library's internal codes, for GetDetailCode.
constexpr uint32_t DETAIL_NAME_LOOKUP_FAILED = 0x80151903;
constexpr uint32_t DETAIL_NAME_LOOKUP_TIMED_OUT = 0x80151904;
constexpr uint32_t DETAIL_MACHINE_REFUSED = 0x80151905;
constexpr uint32_t DETAIL_MACHINE_ACCOUNT_FAILED = 0x80151906;
constexpr uint32_t DETAIL_MACHINE_ACCOUNT_TIMED_OUT = 0x80151907;
constexpr uint32_t DETAIL_AUTHENTICATION_FAILED = 0x80151908;
constexpr uint32_t DETAIL_AUTHENTICATION_TIMED_OUT = 0x80151909;
constexpr uint32_t DETAIL_SERVICE_TICKET_FAILED = 0x8015190A;
constexpr uint32_t DETAIL_SERVICE_TICKET_TIMED_OUT = 0x8015190B;

// The text of a NUL-padded field.
template <size_t Size>
std::string_view TextOf(const std::array<char, Size> &field)
{
    return std::string_view(field.data(), GetTextLength(field));
}

}  // namespace

// --- One exchange

void Logon::BeginExchange(kerberos::Server server, Milliseconds timeout)
{
    exchange = Exchange{};
    exchange.server = server;
    exchange.timeout = timeout;
    exchange.sendNow = true;
    echoBytes = 0;
}

// True once the server's addresses are known. False while the look-up runs, and when it failed, which fails the step.
bool Logon::ResolveServer(Host *host)
{
    if (host->resolved)
        return true;
    HostAddresses addresses;
    LookupState state = interfaces.resolver->Resolve(host->name.data(), &addresses);
    if (state == LookupState::PENDING)
        return false;
    if (state == LookupState::RESOLVED && addresses.count > 0 && addresses.count <= MAX_HOST_ADDRESSES) {
        host->addresses = addresses;
        host->resolved = true;
        return true;
    }
    if (state == LookupState::TIMED_OUT)
        FailStep(Result::NAME_LOOKUP_TIMED_OUT, DETAIL_NAME_LOOKUP_TIMED_OUT);
    else
        FailStep(Result::NAME_LOOKUP_FAILED, DETAIL_NAME_LOOKUP_FAILED);
    return false;
}

void Logon::UpdateExchange(Milliseconds now)
{
    Host &host = hosts[static_cast<size_t>(exchange.server)];
    if (!ResolveServer(&host))
        return;

    // What has arrived first: a reply ends the exchange, and nothing is sent after it.
    std::span<std::byte> received = std::span(receiveBuffer).first(kerberos::MAX_MESSAGE_BYTES);
    size_t size = 0;
    Endpoint from;
    while (interfaces.transport->Receive(kerberos::CLIENT_PORT, received, &size, &from)) {
        Reply reply = HandleServerDatagram(received.first(size));
        if (reply == Reply::ACCEPTED || reply == Reply::FAILED)
            return;
        if (reply == Reply::RESEND)
            exchange.sendNow = true;
    }

    if (!exchange.sendNow && now < exchange.resendAt)
        return;
    // A send that follows an error at once does not count against the attempts; the first send and each repeat do.
    bool immediate = exchange.sendNow && exchange.sends > 0;
    if (!immediate) {
        if (exchange.attempts == REQUEST_ATTEMPTS) {
            FailExchange(true, 0);
            return;
        }
        exchange.attempts++;
    }

    uint32_t nonce = DrawNonce();
    std::span<std::byte> datagram = std::span(sendBuffer).first(kerberos::MAX_MESSAGE_BYTES);
    kerberos::Result built = BuildRequest(nonce, datagram, &size);
    if (built != kerberos::Result::SUCCESS) {
        // A request that does not fit a datagram is never cut or split: nothing is sent and nothing is tried again.
        FailStep(built == kerberos::Result::BUFFER_TOO_SMALL ? Result::REQUEST_TOO_LARGE : Result::INVALID_REQUEST, 0);
        return;
    }
    exchange.nonces[exchange.nonceCount] = nonce;
    exchange.nonceCount++;
    Endpoint server{host.addresses.addresses[exchange.sends % host.addresses.count], kerberos::SERVER_PORT};
    bool sent = interfaces.transport->Send(kerberos::CLIENT_PORT, server, datagram.first(size));
    kerberosDatagramCount++;
    exchange.sends++;
    exchange.sendNow = false;
    exchange.resendAt = now + exchange.timeout;
    if (!sent && phase == Phase::COMBINED_TICKET)
        FailStep(Result::AUTHENTICATION_FAILED, DETAIL_AUTHENTICATION_FAILED);
}

// --- Requests

// What the AS request under way is made of, but for its time, nonce and confounder: a machine asking for its account
// with its first credentials, or the chain's user or machine with the ticket of the exchange before.
kerberos::ASRequestInput Logon::MakeAuthenticationInput() const
{
    kerberos::ASRequestInput input;
    input.titleId = title.titleId;
    input.titleVersion = title.titleVersion;
    input.echo = std::span(echo).first(echoBytes);
    if (phase == Phase::MACHINE_ACCOUNT) {
        input.gamertag = TextOf(firstCredentials.name);
        input.realm = kerberos::MACHINE_ACCOUNT_REALM;
        input.clientKey = firstCredentials.key;
        input.serviceRealm = kerberos::MACHINE_ACCOUNT_REALM;
        return input;
    }
    bool machine = chainIndex == chainUserCount;
    const keys::AccountRecord &account = machine ? machineAccount : chainUsers[chainIndex];
    input.gamertag = TextOf(account.gamertag);
    input.domain = TextOf(account.domain);
    input.realm = TextOf(account.realm);
    input.clientKey = account.key;
    input.serviceRealm = machine ? kerberos::COMBINED_TICKET_REALM : TextOf(account.realm);
    if (chainIndex > 0) {
        input.previousTicket = std::span(previousGrant.ticket).first(previousGrant.ticketBytes);
        input.previousSessionKey = previousGrant.sessionKey;
    }
    return input;
}

kerberos::Result Logon::BuildRequest(uint32_t nonce, std::span<std::byte> datagram, size_t *size)
{
    uint64_t time = TakeTime();
    if (phase != Phase::SERVICE_TICKET) {
        kerberos::ASRequestInput input = MakeAuthenticationInput();
        input.now = time;
        input.nonce = nonce;
        interfaces.environment->FillRandom(input.confounder);
        return kerberos::BuildASRequest(input, datagram, size);
    }
    ticket_cache::ServiceTicket wanted;
    if (!MakeServiceTicketKey(serviceGroup, &wanted))
        return kerberos::Result::INVALID_INPUT;
    kerberos::TGSRequestInput input;
    input.combinedTicket = &combinedTicket.grant;
    input.realm = TextOf(combinedTicket.serviceRealm);
    input.services.titleId = title.titleId;
    input.services.titleVersion = title.titleVersion;
    input.services.gameRegion = title.gameRegion;
    input.services.userIds = combinedTicket.owners.userIds;
    input.services.serviceCount = wanted.serviceCount;
    std::copy_n(wanted.services.ids.begin(), wanted.services.firstCount, input.services.serviceIds.begin());
    std::copy_n(wanted.services.ids.begin() + kerberos::FIRST_SERVICE_SLOTS, wanted.services.extraCount,
                input.services.serviceIds.begin() + wanted.services.firstCount);
    input.now = time;
    input.nonce = nonce;
    interfaces.environment->FillRandom(input.authenticatorConfounder);
    interfaces.environment->FillRandom(input.serviceRequestConfounder);
    return kerberos::BuildTGSRequest(input, datagram, size);
}

// --- Replies

Logon::Reply Logon::HandleServerDatagram(std::span<const std::byte> datagram)
{
    kerberos::MessageType type = kerberos::IdentifyMessage(datagram);
    std::span<const uint32_t> nonces = std::span(exchange.nonces).first(exchange.nonceCount);
    if (type == kerberos::MessageType::SERVER_ERROR) {
        kerberos::KDCError error;
        if (kerberos::ParseKDCError(datagram, &error) != kerberos::Result::SUCCESS || !kerberos::IsErrorTrusted(error, nonces))
            return Reply::IGNORED;
        return HandleServerError(error);
    }
    kerberos::KDCReply reply;
    if (kerberos::ParseKDCReply(datagram, &reply) != kerberos::Result::SUCCESS)
        return Reply::IGNORED;
    if (phase == Phase::SERVICE_TICKET)
        return type == kerberos::MessageType::TGS_REPLY ? HandleServiceReply(reply) : Reply::IGNORED;
    if (type != kerberos::MessageType::AS_REPLY)
        return Reply::IGNORED;
    return phase == Phase::MACHINE_ACCOUNT ? HandleAccountReply(reply) : HandleChainReply(reply);
}

Logon::Reply Logon::HandleServerError(const kerberos::KDCError &error)
{
    bool authentication = phase != Phase::SERVICE_TICKET;
    if (authentication) {
        std::span<const std::byte> handedOut = kerberos::GetErrorEcho(error);
        if (!handedOut.empty()) {
            std::copy(handedOut.begin(), handedOut.end(), echo.begin());
            echoBytes = handedOut.size();
        }
    }
    // The clock follows the server for this error alone.
    if (error.code == kerberos::ERROR_CLOCK_SKEW) {
        interfaces.environment->SetSystemTime(error.serverTime);
        lastSystemTime = 0;
    }
    bool resendable = error.code == kerberos::ERROR_CLOCK_SKEW || (authentication && error.code == kerberos::ERROR_PREAUTHENTICATION_REQUIRED);
    if (resendable && exchange.immediateResends < IMMEDIATE_RESENDS) {
        exchange.immediateResends++;
        return Reply::RESEND;
    }
    FailExchange(false, error.code);
    return Reply::FAILED;
}

// The machine's new account: its id, name, domain, realm and key replace the stored record's, whose other fields
// stay; the record is saved, and the sign-in goes on once the account has had time to reach the other servers.
Logon::Reply Logon::HandleAccountReply(const kerberos::KDCReply &reply)
{
    keys::AccountRecord created;
    std::span<const uint32_t> nonces = std::span(exchange.nonces).first(exchange.nonceCount);
    if (kerberos::ReadAccountCreation(reply, firstCredentials.key, nonces, &created) != kerberos::Result::SUCCESS)
        return Reply::IGNORED;
    machineAccount.userId = created.userId;
    machineAccount.gamertag = created.gamertag;
    machineAccount.domain = created.domain;
    machineAccount.realm = created.realm;
    machineAccount.key = created.key;
    NoteSlowWork(WORK_SAVE_MACHINE_ACCOUNT, Waiting::MACHINE_ACCOUNT_SAVED);
    return Reply::ACCEPTED;
}

void Logon::FinishAccountSave()
{
    if (work.machineAccountResult != keys::Result::SUCCESS) {
        Fail(Result::STORAGE_FAILED, CODE_FAILED);
        return;
    }
    // A new account has no cached tickets, and when the service refuses it too no further one is asked for.
    hasMachineAccount = true;
    trustMachineAccount = false;
    useCombinedCache = false;
    useServiceCache = false;
    phase = Phase::MACHINE_ACCOUNT_SETTLING;
    settledAt = currentTime + MACHINE_ACCOUNT_SETTLE_TIME;
}

// A ticket of the chain: the next exchange is chained to it, and the machine's, the last, is the combined ticket.
Logon::Reply Logon::HandleChainReply(const kerberos::KDCReply &reply)
{
    kerberos::TicketGrant grant;
    std::span<const uint32_t> nonces = std::span(exchange.nonces).first(exchange.nonceCount);
    if (kerberos::ReadTicketGrant(reply, kerberos::SelectReplyKey(MakeAuthenticationInput()), nonces, &grant) != kerberos::Result::SUCCESS)
        return Reply::IGNORED;
    if (chainIndex < chainUserCount) {
        previousGrant = grant;
        chainIndex++;
        BeginExchange(kerberos::Server::AUTHENTICATION, TICKET_TIMEOUT);
        return Reply::ACCEPTED;
    }
    combinedTicket.grant = grant;
    std::copy_n(kerberos::COMBINED_TICKET_REALM.begin(), kerberos::COMBINED_TICKET_REALM.size(), combinedTicket.serviceRealm.begin());
    FinishCombinedTicket(false);
    return Reply::ACCEPTED;
}

// The service ticket and the addresses that come with it. Both must open; a failure of the whole request (the reply's
// first result, where a service says for one that the title needs an update) ends the sign-in with the service's code
// as it is. When the request was to renew a cached ticket that has not expired, the failure is discarded and the
// sign-in goes on with the cached ticket.
Logon::Reply Logon::HandleServiceReply(const kerberos::KDCReply &reply)
{
    ticket_cache::ServiceTicket ticket;
    if (!MakeServiceTicketKey(serviceGroup, &ticket))
        return Reply::IGNORED;
    std::span<const uint32_t> nonces = std::span(exchange.nonces).first(exchange.nonceCount);
    const kerberos::Key &sessionKey = combinedTicket.grant.sessionKey;
    kerberos::ServiceAddresses addresses;
    if (kerberos::ReadServiceAddresses(reply, sessionKey, nonces, ticket.services.compact, &addresses) != kerberos::Result::SUCCESS)
        return Reply::IGNORED;
    if (kerberos::ReadTicketGrant(reply, sessionKey, nonces, &ticket.grant) != kerberos::Result::SUCCESS)
        return Reply::IGNORED;
    if (kerberos::IsFailure(addresses.result)) {
        serviceCode = addresses.result;
        FailStep(Result::SERVICE_REFUSED, 0);
        return Reply::FAILED;
    }

    ticket.gatewayAddress = addresses.gatewayAddress;
    ticket.bandwidth = addresses.bandwidth;
    ticket.userResults = addresses.userResults;
    ticket.userFlags = addresses.userFlags;
    ticket.requestRealm = combinedTicket.serviceRealm;
    // A service the reply has no entry for counts as refused.
    std::array<kerberos::ServiceAnswer, kerberos::SERVICE_SLOTS> answers = kerberos::MatchServiceResults(addresses, ticket.services);
    bool anyRefused = false;
    for (size_t slot = 0; slot < kerberos::SERVICE_SLOTS; slot++) {
        bool extra = slot >= kerberos::FIRST_SERVICE_SLOTS;
        bool used = extra ? slot - kerberos::FIRST_SERVICE_SLOTS < ticket.services.extraCount : slot < ticket.services.firstCount;
        if (!used)
            continue;
        ticket.serviceResults[slot] = answers[slot].answered ? answers[slot].result : CODE_SERVICE_TEMPORARILY_UNAVAILABLE;
        ticket.servicePorts[slot] = answers[slot].answered ? answers[slot].port : 0;
        anyRefused = anyRefused || kerberos::IsFailure(ticket.serviceResults[slot]);
    }
    AdoptServiceTicket(serviceGroup, ticket);
    for (size_t slot = 0; slot < kerberos::SERVICE_SLOTS; slot++) {
        // An unused slot's id is 0, which is no service's.
        ServiceInfo *service = answers[slot].answered ? nullptr : FindService(ticket.services.ids[slot]);
        if (service != nullptr)
            service->state = ServiceState::NOT_ANSWERED;
    }
    // Only a reply that refused nothing is worth finding again.
    if (!anyRefused) {
        work.serviceGroupsToStore |= 1U << serviceGroup;
        NoteSlowWork(WORK_STORE_SERVICE_TICKET, Waiting::NONE);
    }
    FinishServiceTicket(false);
    return Reply::ACCEPTED;
}

// --- Failures

// The exchange under way got no answer in all its attempts, or a server's error ended it.
void Logon::FailExchange(bool timedOut, int32_t errorCode)
{
    serverErrorCode = errorCode;
    bool unknownOrRefused = errorCode == kerberos::ERROR_CLIENT_UNKNOWN || errorCode == kerberos::ERROR_PREAUTHENTICATION_FAILED;
    if (phase == Phase::MACHINE_ACCOUNT) {
        if (timedOut)
            Fail(Result::MACHINE_ACCOUNT_TIMED_OUT, DETAIL_MACHINE_ACCOUNT_TIMED_OUT);
        else if (unknownOrRefused || errorCode == kerberos::ERROR_CLIENT_REVOKED)
            Fail(Result::MACHINE_REFUSED, DETAIL_MACHINE_REFUSED);
        else
            Fail(Result::MACHINE_ACCOUNT_FAILED, DETAIL_MACHINE_ACCOUNT_FAILED);
        return;
    }
    if (phase == Phase::COMBINED_TICKET) {
        if (timedOut) {
            FailStep(Result::AUTHENTICATION_TIMED_OUT, DETAIL_AUTHENTICATION_TIMED_OUT);
            return;
        }
        bool machine = chainIndex == chainUserCount;
        if (machine && trustMachineAccount) {
            // The service refuses the stored machine account: a new one is asked for, once.
            trustMachineAccount = false;
            useCombinedCache = false;
            useServiceCache = false;
            hasCombinedFallback = false;
            EnterMachineAccount();
            return;
        }
        if (!machine && unknownOrRefused) {
            Fail(Result::INVALID_USER, DETAIL_AUTHENTICATION_FAILED);
            return;
        }
        FailStep(Result::AUTHENTICATION_FAILED, DETAIL_AUTHENTICATION_FAILED);
        return;
    }
    if (timedOut) {
        FailStep(Result::SERVICE_TICKET_TIMED_OUT, DETAIL_SERVICE_TICKET_TIMED_OUT);
        return;
    }
    bool ticketRefused = errorCode == kerberos::ERROR_TICKET_REVOKED || errorCode == kerberos::ERROR_INTEGRITY_CHECK_FAILED ||
                         errorCode == kerberos::ERROR_TICKET_EXPIRED;
    if (ticketRefused && combinedFromCache) {
        // The cached combined ticket is no good any more: the chain is run again, and no cached ticket serves.
        useCombinedCache = false;
        allowCachedFallback = false;
        EnterCombinedTicket();
        return;
    }
    if (ticketRefused) {
        Fail(Result::SERVICE_TICKET_FAILED, DETAIL_SERVICE_TICKET_FAILED);
        return;
    }
    FailStep(Result::SERVICE_TICKET_FAILED, DETAIL_SERVICE_TICKET_FAILED);
}

}  // namespace xodk::online::logon
