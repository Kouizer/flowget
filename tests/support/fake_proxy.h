#ifndef FLOWGET_TEST_FAKE_PROXY_H
#define FLOWGET_TEST_FAKE_PROXY_H

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace flowget::test {

// One request observed by a fake proxy. Header names are lowercased and values are trimmed.
struct ProxyRequest {
    std::string method;
    // Absolute URI for a plain HTTP proxy request, authority (host:port) for CONNECT.
    std::string target;
    std::map<std::string, std::string> headers;
};

// A loopback TCP port that is bound and immediately released, so a connect to it is refused
// promptly. Used by the leak tests for a closed proxy port.
[[nodiscard]] std::uint16_t unused_loopback_port();

// Plain HTTP forward proxy (S9e fake proxy): accepts absolute-form requests, records them, checks
// an optional Proxy-Authorization value, strips proxy headers and relays the request/response to
// the origin in `target`. One request per connection; no TLS and no CONNECT.
class HttpForwardProxy {
public:
    // Empty expected_proxy_authorization disables the check. A mismatch gets 407.
    explicit HttpForwardProxy(std::string expected_proxy_authorization = {});
    ~HttpForwardProxy();

    HttpForwardProxy(const HttpForwardProxy&) = delete;
    HttpForwardProxy& operator=(const HttpForwardProxy&) = delete;
    HttpForwardProxy(HttpForwardProxy&&) = delete;
    HttpForwardProxy& operator=(HttpForwardProxy&&) = delete;

    [[nodiscard]] std::uint16_t port() const;
    [[nodiscard]] std::vector<ProxyRequest> requests() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Records an HTTPS CONNECT request and answers "200 Connection established" before closing the
// connection (no TLS is spoken inside the tunnel). A missing/wrong optional Proxy-Authorization
// gets 407.
class ConnectRecordingProxy {
public:
    explicit ConnectRecordingProxy(std::string expected_proxy_authorization = {});
    ~ConnectRecordingProxy();

    ConnectRecordingProxy(const ConnectRecordingProxy&) = delete;
    ConnectRecordingProxy& operator=(const ConnectRecordingProxy&) = delete;
    ConnectRecordingProxy(ConnectRecordingProxy&&) = delete;
    ConnectRecordingProxy& operator=(ConnectRecordingProxy&&) = delete;

    [[nodiscard]] std::uint16_t port() const;
    [[nodiscard]] std::vector<ProxyRequest> requests() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct Socks5Greeting {
    std::vector<std::uint8_t> methods;
};

struct Socks5Auth {
    std::string username;
    std::string password;
};

struct Socks5ConnectRequest {
    // 0x01 IPv4, 0x03 domain name, 0x04 IPv6.
    std::uint8_t address_type = 0;
    std::string address;
    std::uint16_t port = 0;
};

// Minimal SOCKS5 server (RFC 1928/1929): records the greeting, optional user/pass sub-negotiation
// and CONNECT request, answers success and relays one HTTP request/response to the requested
// target. Domains ending in ".invalid" are mapped to 127.0.0.1 so a test can use a non-resolvable
// name and prove that socks5h:// sends the domain to the proxy instead of resolving it locally.
class Socks5Proxy {
public:
    // Empty expected_username disables authentication (method 0x00 is selected).
    Socks5Proxy(std::string expected_username = {}, std::string expected_password = {});
    ~Socks5Proxy();

    Socks5Proxy(const Socks5Proxy&) = delete;
    Socks5Proxy& operator=(const Socks5Proxy&) = delete;
    Socks5Proxy(Socks5Proxy&&) = delete;
    Socks5Proxy& operator=(Socks5Proxy&&) = delete;

    [[nodiscard]] std::uint16_t port() const;
    [[nodiscard]] std::vector<Socks5Greeting> greetings() const;
    [[nodiscard]] std::vector<Socks5Auth> authentications() const;
    [[nodiscard]] std::vector<Socks5ConnectRequest> connect_requests() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Captures the first bytes a client sends to a proxy that speaks another protocol (the https://
// and socks4 acceptance tests) and then closes the connection.
class RawCaptureListener {
public:
    RawCaptureListener();
    ~RawCaptureListener();

    RawCaptureListener(const RawCaptureListener&) = delete;
    RawCaptureListener& operator=(const RawCaptureListener&) = delete;
    RawCaptureListener(RawCaptureListener&&) = delete;
    RawCaptureListener& operator=(RawCaptureListener&&) = delete;

    [[nodiscard]] std::uint16_t port() const;
    [[nodiscard]] std::vector<std::string> captured() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace flowget::test

#endif /* FLOWGET_TEST_FAKE_PROXY_H */
