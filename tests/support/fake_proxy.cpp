// windows.h (pulled in by winsock2.h) defines min/max as macros, which breaks std::min/std::max.
// NOMINMAX must be set before the first Windows header is included.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#endif

#include "fake_proxy.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace flowget::test {
namespace {

#ifdef _WIN32
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;

using SocketLength = int;
using SocketIoSize = int;
using IoResult = int;

int send_flags() {
    return 0; // MSG_NOSIGNAL does not exist on Windows; there is no SIGPIPE either.
}

int close_socket(SocketHandle socket) {
    return ::closesocket(socket);
}

void shutdown_socket(SocketHandle socket) {
    static_cast<void>(::shutdown(socket, SD_BOTH));
}
#else
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;

using SocketLength = socklen_t;
using SocketIoSize = std::size_t;
using IoResult = ssize_t;

int send_flags() {
    return MSG_NOSIGNAL;
}

int close_socket(SocketHandle socket) {
    return ::close(socket);
}

void shutdown_socket(SocketHandle socket) {
    static_cast<void>(::shutdown(socket, SHUT_RDWR));
}
#endif

void ensure_winsock() {
#ifdef _WIN32
    static std::once_flag flag;
    std::call_once(flag, [] {
        WSADATA data{};
        static_cast<void>(WSAStartup(MAKEWORD(2, 2), &data));
    });
#endif
}

void set_io_timeout(SocketHandle socket) {
#ifdef _WIN32
    const DWORD timeout_ms = 5000;
    static_cast<void>(::setsockopt(socket,
                                   SOL_SOCKET,
                                   SO_RCVTIMEO,
                                   reinterpret_cast<const char*>(&timeout_ms),
                                   sizeof(timeout_ms)));
    static_cast<void>(::setsockopt(socket,
                                   SOL_SOCKET,
                                   SO_SNDTIMEO,
                                   reinterpret_cast<const char*>(&timeout_ms),
                                   sizeof(timeout_ms)));
#else
    const timeval timeout{5, 0};
    static_cast<void>(::setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)));
    static_cast<void>(::setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)));
#endif
}

std::string lowercase(std::string_view text) {
    std::string result{text};
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return result;
}

std::string_view trim(std::string_view text) {
    const auto is_space = [](unsigned char character) { return std::isspace(character) != 0; };
    while (!text.empty() && is_space(static_cast<unsigned char>(text.front()))) {
        text.remove_prefix(1);
    }
    while (!text.empty() && is_space(static_cast<unsigned char>(text.back()))) {
        text.remove_suffix(1);
    }
    return text;
}

bool send_all(SocketHandle socket, const char* data, std::size_t size) {
    std::size_t sent = 0;
    while (sent < size) {
        const std::size_t remaining = size - sent;
        const auto piece = static_cast<SocketIoSize>(std::min<std::size_t>(remaining, 64 * 1024));
        const IoResult written = ::send(socket, data + sent, piece, send_flags());
        if (written <= 0) {
            return false;
        }
        sent += static_cast<std::size_t>(written);
    }
    return true;
}

bool recv_exact(SocketHandle socket, void* data, std::size_t size) {
    auto* bytes = static_cast<char*>(data);
    std::size_t received_total = 0;
    while (received_total < size) {
        const std::size_t remaining = size - received_total;
        const auto piece = static_cast<SocketIoSize>(std::min<std::size_t>(remaining, 64 * 1024));
        const IoResult received = ::recv(socket, bytes + received_total, piece, 0);
        if (received <= 0) {
            return false;
        }
        received_total += static_cast<std::size_t>(received);
    }
    return true;
}

bool read_http_head(SocketHandle socket, std::string& buffer) {
    char chunk[4096];
    while (buffer.find("\r\n\r\n") == std::string::npos) {
        if (buffer.size() > 64 * 1024) {
            return false;
        }
        const IoResult received =
            ::recv(socket, chunk, static_cast<SocketIoSize>(sizeof(chunk)), 0);
        if (received <= 0) {
            return false;
        }
        buffer.append(chunk, static_cast<std::size_t>(received));
    }
    return true;
}

bool parse_http_request(const std::string& head, ProxyRequest& request) {
    const std::size_t line_end = head.find("\r\n");
    if (line_end == std::string::npos) {
        return false;
    }
    const std::string_view request_line{head.data(), line_end};
    const std::size_t first_space = request_line.find(' ');
    if (first_space == std::string_view::npos) {
        return false;
    }
    const std::size_t second_space = request_line.find(' ', first_space + 1);
    if (second_space == std::string_view::npos) {
        return false;
    }
    request.method = std::string{request_line.substr(0, first_space)};
    request.target =
        std::string{request_line.substr(first_space + 1, second_space - first_space - 1)};

    std::size_t position = line_end + 2;
    while (position < head.size()) {
        const std::size_t end = head.find("\r\n", position);
        if (end == std::string::npos || end == position) {
            break;
        }
        const std::string_view line{head.data() + position, end - position};
        const std::size_t colon = line.find(':');
        if (colon != std::string_view::npos) {
            request.headers[lowercase(trim(line.substr(0, colon)))] =
                std::string{trim(line.substr(colon + 1))};
        }
        position = end + 2;
    }
    return true;
}

SocketHandle connect_tcp(const std::string& host, std::uint16_t port) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* addresses = nullptr;
    const std::string port_text = std::to_string(port);
    if (::getaddrinfo(host.c_str(), port_text.c_str(), &hints, &addresses) != 0) {
        return kInvalidSocket;
    }
    SocketHandle connected = kInvalidSocket;
    for (addrinfo* current = addresses; current != nullptr; current = current->ai_next) {
        const SocketHandle socket =
            ::socket(current->ai_family, current->ai_socktype, current->ai_protocol);
        if (socket == kInvalidSocket) {
            continue;
        }
        if (::connect(socket, current->ai_addr, static_cast<SocketLength>(current->ai_addrlen)) ==
            0) {
            connected = socket;
            break;
        }
        static_cast<void>(close_socket(socket));
    }
    ::freeaddrinfo(addresses);
    if (connected != kInvalidSocket) {
        set_io_timeout(connected);
    }
    return connected;
}

bool parse_port(std::string_view text, std::uint16_t& port) {
    if (text.empty()) {
        return false;
    }
    unsigned long value = 0;
    for (const char character : text) {
        if (character < '0' || character > '9') {
            return false;
        }
        value = value * 10U + static_cast<unsigned long>(character - '0');
        if (value > 65535U) {
            return false;
        }
    }
    if (value == 0U) {
        return false;
    }
    port = static_cast<std::uint16_t>(value);
    return true;
}

// Parses `http://host[:port]/path?query` (the absolute-form target a plain HTTP proxy receives)
// into the origin host/port and the origin-form request target. Userinfo is dropped: it belongs to
// the origin request's Authorization header, not to the proxy's routing.
bool parse_absolute_http_uri(std::string_view target,
                             std::string& host,
                             std::uint16_t& port,
                             std::string& path) {
    constexpr std::string_view kScheme = "http://";
    if (!target.starts_with(kScheme)) {
        return false;
    }
    const std::size_t authority_start = kScheme.size();
    const std::size_t authority_end = target.find_first_of("/?#", authority_start);
    std::string_view authority =
        authority_end == std::string_view::npos
            ? target.substr(authority_start)
            : target.substr(authority_start, authority_end - authority_start);
    const std::size_t at = authority.rfind('@');
    if (at != std::string_view::npos) {
        authority.remove_prefix(at + 1);
    }
    if (authority.empty()) {
        return false;
    }

    port = 80;
    std::string_view host_view;
    if (authority.front() == '[') {
        const std::size_t close = authority.find(']');
        if (close == std::string_view::npos) {
            return false;
        }
        host_view = authority.substr(1, close - 1);
        if (close + 1 < authority.size()) {
            if (authority[close + 1] != ':' || !parse_port(authority.substr(close + 2), port)) {
                return false;
            }
        }
    } else {
        const std::size_t colon = authority.rfind(':');
        if (colon == std::string_view::npos) {
            host_view = authority;
        } else {
            host_view = authority.substr(0, colon);
            if (!parse_port(authority.substr(colon + 1), port)) {
                return false;
            }
        }
    }
    if (host_view.empty()) {
        return false;
    }
    host = std::string{host_view};

    if (authority_end == std::string_view::npos) {
        path = "/";
    } else if (target[authority_end] == '/') {
        path = std::string{target.substr(authority_end)};
    } else {
        path = "/" + std::string{target.substr(authority_end)};
    }
    return true;
}

void send_status_response(SocketHandle client,
                          int status,
                          std::string_view reason,
                          std::string_view extra_headers = {}) {
    std::string response = "HTTP/1.1 " + std::to_string(status) + " " + std::string{reason} +
                           "\r\nContent-Length: 0\r\nConnection: close\r\n";
    response.append(extra_headers);
    response.append("\r\n");
    static_cast<void>(send_all(client, response.data(), response.size()));
}

std::string numeric_address(int family, const void* address) {
    char text[INET6_ADDRSTRLEN] = {};
#ifdef _WIN32
    if (::InetNtopA(family, address, text, static_cast<DWORD>(sizeof(text))) == nullptr) {
        return {};
    }
#else
    if (::inet_ntop(family, address, text, sizeof(text)) == nullptr) {
        return {};
    }
#endif
    return text;
}

// Shared accept loop for the fake servers below: loopback listener, one worker thread per accepted
// connection, deterministic teardown that shuts active sockets down before joining.
class AcceptServer {
public:
    explicit AcceptServer(std::function<void(SocketHandle)> handler)
        : handler_(std::move(handler)) {
        ensure_winsock();
        const SocketHandle listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener == kInvalidSocket) {
            throw std::runtime_error("fake proxy: socket() failed");
        }

        const int reuse = 1;
        static_cast<void>(::setsockopt(listener,
                                       SOL_SOCKET,
                                       SO_REUSEADDR,
                                       reinterpret_cast<const char*>(&reuse),
                                       sizeof(reuse)));

        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;

        if (::bind(listener,
                   reinterpret_cast<sockaddr*>(&address),
                   static_cast<SocketLength>(sizeof(address))) != 0 ||
            ::listen(listener, 16) != 0) {
            static_cast<void>(close_socket(listener));
            throw std::runtime_error("fake proxy: bind/listen failed");
        }

        SocketLength length = static_cast<SocketLength>(sizeof(address));
        if (::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
            static_cast<void>(close_socket(listener));
            throw std::runtime_error("fake proxy: getsockname() failed");
        }
        port_ = ntohs(address.sin_port);
        listener_.store(listener, std::memory_order_relaxed);
        thread_ = std::jthread([this](std::stop_token token) { accept_loop(token); });
    }

    ~AcceptServer() {
        stopping_.store(true);
        thread_.request_stop();
        const SocketHandle listening =
            listener_.exchange(kInvalidSocket, std::memory_order_relaxed);
        if (listening != kInvalidSocket) {
            shutdown_socket(listening);
            static_cast<void>(close_socket(listening));
        }
        if (thread_.joinable()) {
            thread_.join();
        }

        std::vector<std::jthread> pending;
        {
            const std::lock_guard<std::mutex> guard(mutex_);
            for (const SocketHandle socket : active_) {
                shutdown_socket(socket);
            }
            pending = std::move(workers_);
        }
        for (std::jthread& worker : pending) {
            if (worker.joinable()) {
                worker.join();
            }
        }
    }

    AcceptServer(const AcceptServer&) = delete;
    AcceptServer& operator=(const AcceptServer&) = delete;
    AcceptServer(AcceptServer&&) = delete;
    AcceptServer& operator=(AcceptServer&&) = delete;

    [[nodiscard]] std::uint16_t port() const {
        return port_;
    }

private:
    void accept_loop(std::stop_token token) {
        while (!token.stop_requested() && !stopping_.load()) {
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            SocketLength address_length = static_cast<SocketLength>(sizeof(address));
            const SocketHandle listening = listener_.load(std::memory_order_relaxed);
            if (listening == kInvalidSocket) {
                return;
            }
            const SocketHandle client =
                ::accept(listening, reinterpret_cast<sockaddr*>(&address), &address_length);
            if (client == kInvalidSocket) {
                if (stopping_.load()) {
                    return;
                }
                continue;
            }
            set_io_timeout(client);
            const std::lock_guard<std::mutex> guard(mutex_);
            active_.insert(client);
            workers_.emplace_back([this, client] { run_connection(client); });
        }
    }

    void run_connection(SocketHandle client) {
        try {
            handler_(client);
        } catch (...) {
            // A test server must never terminate the process on an allocation failure in a worker.
        }
        static_cast<void>(close_socket(client));
        const std::lock_guard<std::mutex> guard(mutex_);
        active_.erase(client);
    }

    std::function<void(SocketHandle)> handler_;
    std::atomic<SocketHandle> listener_{kInvalidSocket};
    std::uint16_t port_ = 0;
    std::atomic<bool> stopping_{false};
    std::jthread thread_;
    std::mutex mutex_;
    std::vector<std::jthread> workers_;
    std::set<SocketHandle> active_;
};

} // namespace

std::uint16_t unused_loopback_port() {
    ensure_winsock();
    const SocketHandle socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket == kInvalidSocket) {
        throw std::runtime_error("unused_loopback_port: socket() failed");
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    if (::bind(socket,
               reinterpret_cast<sockaddr*>(&address),
               static_cast<SocketLength>(sizeof(address))) != 0) {
        static_cast<void>(close_socket(socket));
        throw std::runtime_error("unused_loopback_port: bind() failed");
    }
    SocketLength length = static_cast<SocketLength>(sizeof(address));
    if (::getsockname(socket, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
        static_cast<void>(close_socket(socket));
        throw std::runtime_error("unused_loopback_port: getsockname() failed");
    }
    const std::uint16_t port = ntohs(address.sin_port);
    static_cast<void>(close_socket(socket));
    return port;
}

struct HttpForwardProxy::Impl {
    explicit Impl(std::string expected) : expected_auth(std::move(expected)) {
        server =
            std::make_unique<AcceptServer>([this](SocketHandle client) { handle_client(client); });
    }

    void handle_client(SocketHandle client) {
        std::string head;
        if (!read_http_head(client, head)) {
            return;
        }
        ProxyRequest request;
        if (!parse_http_request(head, request)) {
            send_status_response(client, 400, "Bad Request");
            return;
        }
        {
            const std::lock_guard<std::mutex> guard(mutex);
            requests.push_back(request);
        }

        if (!expected_auth.empty()) {
            const auto header = request.headers.find("proxy-authorization");
            if (header == request.headers.end() || header->second != expected_auth) {
                send_status_response(client,
                                     407,
                                     "Proxy Authentication Required",
                                     "Proxy-Authenticate: Basic realm=\"flowget-test\"\r\n");
                return;
            }
        }

        std::string host;
        std::uint16_t port = 0;
        std::string path;
        if (!parse_absolute_http_uri(request.target, host, port, path)) {
            send_status_response(client, 400, "Bad Request");
            return;
        }

        const SocketHandle origin = connect_tcp(host, port);
        if (origin == kInvalidSocket) {
            send_status_response(client, 502, "Bad Gateway");
            return;
        }

        // Forward origin-form with the hop-by-hop proxy headers removed. The proxy credential must
        // never reach the origin.
        std::string outgoing = request.method + " " + path + " HTTP/1.1\r\n";
        for (const auto& [name, value] : request.headers) {
            if (name == "proxy-authorization" || name == "proxy-connection" ||
                name == "connection") {
                continue;
            }
            outgoing += name + ": " + value + "\r\n";
        }
        outgoing += "Connection: close\r\n\r\n";

        if (!send_all(origin, outgoing.data(), outgoing.size())) {
            static_cast<void>(close_socket(origin));
            return;
        }

        char buffer[16 * 1024];
        while (true) {
            const IoResult received =
                ::recv(origin, buffer, static_cast<SocketIoSize>(sizeof(buffer)), 0);
            if (received <= 0) {
                break;
            }
            if (!send_all(client, buffer, static_cast<std::size_t>(received))) {
                break;
            }
        }
        static_cast<void>(close_socket(origin));
    }

    std::string expected_auth;
    std::mutex mutex;
    std::vector<ProxyRequest> requests;
    // Declared last so the accept thread joins before the state above is destroyed.
    std::unique_ptr<AcceptServer> server;
};

HttpForwardProxy::HttpForwardProxy(std::string expected_proxy_authorization)
    : impl_(std::make_unique<Impl>(std::move(expected_proxy_authorization))) {}

HttpForwardProxy::~HttpForwardProxy() = default;

std::uint16_t HttpForwardProxy::port() const {
    return impl_->server->port();
}

std::vector<ProxyRequest> HttpForwardProxy::requests() const {
    const std::lock_guard<std::mutex> guard(impl_->mutex);
    return impl_->requests;
}

struct ConnectRecordingProxy::Impl {
    explicit Impl(std::string expected) : expected_auth(std::move(expected)) {
        server =
            std::make_unique<AcceptServer>([this](SocketHandle client) { handle_client(client); });
    }

    void handle_client(SocketHandle client) {
        std::string head;
        if (!read_http_head(client, head)) {
            return;
        }
        ProxyRequest request;
        if (!parse_http_request(head, request)) {
            send_status_response(client, 400, "Bad Request");
            return;
        }
        {
            const std::lock_guard<std::mutex> guard(mutex);
            requests.push_back(request);
        }
        if (!expected_auth.empty()) {
            const auto header = request.headers.find("proxy-authorization");
            if (header == request.headers.end() || header->second != expected_auth) {
                send_status_response(client,
                                     407,
                                     "Proxy Authentication Required",
                                     "Proxy-Authenticate: Basic realm=\"flowget-test\"\r\n");
                return;
            }
        }
        constexpr std::string_view kEstablished = "HTTP/1.1 200 Connection established\r\n\r\n";
        static_cast<void>(send_all(client, kEstablished.data(), kEstablished.size()));
        shutdown_socket(client);
    }

    std::string expected_auth;
    std::mutex mutex;
    std::vector<ProxyRequest> requests;
    std::unique_ptr<AcceptServer> server;
};

ConnectRecordingProxy::ConnectRecordingProxy(std::string expected_proxy_authorization)
    : impl_(std::make_unique<Impl>(std::move(expected_proxy_authorization))) {}

ConnectRecordingProxy::~ConnectRecordingProxy() = default;

std::uint16_t ConnectRecordingProxy::port() const {
    return impl_->server->port();
}

std::vector<ProxyRequest> ConnectRecordingProxy::requests() const {
    const std::lock_guard<std::mutex> guard(impl_->mutex);
    return impl_->requests;
}

struct Socks5Proxy::Impl {
    Impl(std::string username, std::string password)
        : expected_username(std::move(username)), expected_password(std::move(password)) {
        server =
            std::make_unique<AcceptServer>([this](SocketHandle client) { handle_client(client); });
    }

    void handle_client(SocketHandle client) {
        std::uint8_t greeting_header[2] = {};
        if (!recv_exact(client, greeting_header, sizeof(greeting_header)) ||
            greeting_header[0] != 0x05) {
            return;
        }
        Socks5Greeting greeting;
        greeting.methods.resize(greeting_header[1]);
        if (!greeting.methods.empty() &&
            !recv_exact(client, greeting.methods.data(), greeting.methods.size())) {
            return;
        }
        {
            const std::lock_guard<std::mutex> guard(mutex);
            greetings.push_back(greeting);
        }

        const auto offered = [&greeting](std::uint8_t method) {
            return std::find(greeting.methods.begin(), greeting.methods.end(), method) !=
                   greeting.methods.end();
        };
        std::uint8_t chosen = 0xFF;
        if (!expected_username.empty()) {
            if (offered(0x02)) {
                chosen = 0x02;
            }
        } else if (offered(0x00)) {
            chosen = 0x00;
        } else if (offered(0x02)) {
            chosen = 0x02;
        }
        const std::uint8_t method_reply[2] = {0x05, chosen};
        if (!send_all(client, reinterpret_cast<const char*>(method_reply), sizeof(method_reply)) ||
            chosen == 0xFF) {
            return;
        }

        if (chosen == 0x02) {
            std::uint8_t auth_head[2] = {};
            if (!recv_exact(client, auth_head, sizeof(auth_head)) || auth_head[0] != 0x01) {
                return;
            }
            std::string username(auth_head[1], '\0');
            if (!username.empty() && !recv_exact(client, username.data(), username.size())) {
                return;
            }
            std::uint8_t password_length = 0;
            if (!recv_exact(client, &password_length, 1)) {
                return;
            }
            std::string password(password_length, '\0');
            if (!password.empty() && !recv_exact(client, password.data(), password.size())) {
                return;
            }
            {
                const std::lock_guard<std::mutex> guard(mutex);
                authentications.push_back(Socks5Auth{username, password});
            }
            const bool accepted = expected_username.empty() ||
                                  (username == expected_username && password == expected_password);
            const std::uint8_t auth_reply[2] = {0x01,
                                                static_cast<std::uint8_t>(accepted ? 0x00 : 0x01)};
            if (!send_all(client, reinterpret_cast<const char*>(auth_reply), sizeof(auth_reply)) ||
                !accepted) {
                return;
            }
        }

        std::uint8_t request_header[4] = {};
        if (!recv_exact(client, request_header, sizeof(request_header)) ||
            request_header[0] != 0x05 || request_header[1] != 0x01) {
            send_socks_failure(client, 0x07);
            return;
        }
        Socks5ConnectRequest connect;
        connect.address_type = request_header[3];
        if (connect.address_type == 0x01) {
            std::uint8_t address[4] = {};
            if (!recv_exact(client, address, sizeof(address))) {
                return;
            }
            connect.address = numeric_address(AF_INET, address);
        } else if (connect.address_type == 0x03) {
            std::uint8_t length = 0;
            if (!recv_exact(client, &length, 1)) {
                return;
            }
            connect.address.resize(length);
            if (length > 0 && !recv_exact(client, connect.address.data(), length)) {
                return;
            }
        } else if (connect.address_type == 0x04) {
            std::uint8_t address[16] = {};
            if (!recv_exact(client, address, sizeof(address))) {
                return;
            }
            connect.address = numeric_address(AF_INET6, address);
        } else {
            send_socks_failure(client, 0x08);
            return;
        }
        std::uint8_t port_bytes[2] = {};
        if (!recv_exact(client, port_bytes, sizeof(port_bytes))) {
            return;
        }
        connect.port =
            static_cast<std::uint16_t>((static_cast<std::uint16_t>(port_bytes[0]) << 8U) |
                                       static_cast<std::uint16_t>(port_bytes[1]));
        {
            const std::lock_guard<std::mutex> guard(mutex);
            connect_requests.push_back(connect);
        }
        if (connect.address.empty()) {
            send_socks_failure(client, 0x01);
            return;
        }

        // socks5h:// sends a domain for the proxy to resolve. The tests use a .invalid name to
        // prove that, and the fake proxy maps it to loopback so the relay reaches the local server.
        std::string relay_host = connect.address;
        if (connect.address_type == 0x03 &&
            (relay_host == "flowget-proxy.invalid" || relay_host.ends_with(".invalid"))) {
            relay_host = "127.0.0.1";
        }
        const SocketHandle origin = connect_tcp(relay_host, connect.port);
        if (origin == kInvalidSocket) {
            send_socks_failure(client, 0x05);
            return;
        }
        const std::uint8_t success[10] = {0x05, 0x00, 0x00, 0x01, 0, 0, 0, 0, 0, 0};
        if (!send_all(client, reinterpret_cast<const char*>(success), sizeof(success))) {
            static_cast<void>(close_socket(origin));
            return;
        }

        // One HTTP request/response per tunnel: read the origin-form request head and relay the
        // response until the origin closes (the test server always sends Connection: close).
        std::string head;
        if (!read_http_head(client, head) || !send_all(origin, head.data(), head.size())) {
            static_cast<void>(close_socket(origin));
            return;
        }
        char buffer[16 * 1024];
        while (true) {
            const IoResult received =
                ::recv(origin, buffer, static_cast<SocketIoSize>(sizeof(buffer)), 0);
            if (received <= 0) {
                break;
            }
            if (!send_all(client, buffer, static_cast<std::size_t>(received))) {
                break;
            }
        }
        static_cast<void>(close_socket(origin));
    }

    static void send_socks_failure(SocketHandle client, std::uint8_t reply_code) {
        const std::uint8_t failure[10] = {0x05, reply_code, 0x00, 0x01, 0, 0, 0, 0, 0, 0};
        static_cast<void>(
            send_all(client, reinterpret_cast<const char*>(failure), sizeof(failure)));
    }

    std::string expected_username;
    std::string expected_password;
    std::mutex mutex;
    std::vector<Socks5Greeting> greetings;
    std::vector<Socks5Auth> authentications;
    std::vector<Socks5ConnectRequest> connect_requests;
    std::unique_ptr<AcceptServer> server;
};

Socks5Proxy::Socks5Proxy(std::string expected_username, std::string expected_password)
    : impl_(std::make_unique<Impl>(std::move(expected_username), std::move(expected_password))) {}

Socks5Proxy::~Socks5Proxy() = default;

std::uint16_t Socks5Proxy::port() const {
    return impl_->server->port();
}

std::vector<Socks5Greeting> Socks5Proxy::greetings() const {
    const std::lock_guard<std::mutex> guard(impl_->mutex);
    return impl_->greetings;
}

std::vector<Socks5Auth> Socks5Proxy::authentications() const {
    const std::lock_guard<std::mutex> guard(impl_->mutex);
    return impl_->authentications;
}

std::vector<Socks5ConnectRequest> Socks5Proxy::connect_requests() const {
    const std::lock_guard<std::mutex> guard(impl_->mutex);
    return impl_->connect_requests;
}

struct RawCaptureListener::Impl {
    Impl() {
        server = std::make_unique<AcceptServer>([this](SocketHandle client) {
            char buffer[512];
            const IoResult received =
                ::recv(client, buffer, static_cast<SocketIoSize>(sizeof(buffer)), 0);
            if (received > 0) {
                const std::lock_guard<std::mutex> guard(mutex);
                captured.emplace_back(buffer, static_cast<std::size_t>(received));
            }
        });
    }

    std::mutex mutex;
    std::vector<std::string> captured;
    std::unique_ptr<AcceptServer> server;
};

RawCaptureListener::RawCaptureListener() : impl_(std::make_unique<Impl>()) {}

RawCaptureListener::~RawCaptureListener() = default;

std::uint16_t RawCaptureListener::port() const {
    return impl_->server->port();
}

std::vector<std::string> RawCaptureListener::captured() const {
    const std::lock_guard<std::mutex> guard(impl_->mutex);
    return impl_->captured;
}

} // namespace flowget::test
