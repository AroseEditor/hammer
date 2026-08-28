#pragma once

#include "net_compat.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <thread>
#include <vector>

namespace hammer::testing {

struct ServerOptions {
  std::string response =
      "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 5\r\n\r\nhello";
  bool close_after_response = false;
  bool close_before_response = false;
  bool never_respond = false;
  int responses_before_close = 0;
  int stall_after_responses = 0;
  int stall_ms = 0;
};

inline uint16_t reserve_closed_port() {
  const net::socket_t probe = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = 0;
  ::bind(probe, reinterpret_cast<sockaddr*>(&address), sizeof(address));
  ::listen(probe, 1);

  sockaddr_in bound{};
  socklen_t length = sizeof(bound);
  ::getsockname(probe, reinterpret_cast<sockaddr*>(&bound), &length);
  const uint16_t port = ntohs(bound.sin_port);
  net::close_socket(probe);
  return port;
}

class MockServer {
public:
  explicit MockServer(ServerOptions options) : options_(std::move(options)) {
    listener_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    ::bind(listener_, reinterpret_cast<sockaddr*>(&address), sizeof(address));
    ::listen(listener_, 256);

    sockaddr_in bound{};
    socklen_t length = sizeof(bound);
    ::getsockname(listener_, reinterpret_cast<sockaddr*>(&bound), &length);
    port_ = ntohs(bound.sin_port);

    handlers_.reserve(kHandlerCount);
    for (size_t i = 0; i < kHandlerCount; ++i) handlers_.emplace_back([this] { handle_loop(); });
    acceptor_ = std::thread([this] { accept_loop(); });
  }

  ~MockServer() {
    running_ = false;

    // exactly one thread ever blocks in accept, so a single wake-up cannot be stolen
    wake_accept();
    if (acceptor_.joinable()) acceptor_.join();

    queue_ready_.notify_all();
    for (std::thread& handler : handlers_) {
      if (handler.joinable()) handler.join();
    }

    while (!queue_.empty()) {
      net::close_socket(queue_.front());
      queue_.pop_front();
    }
    if (net::valid(listener_)) {
      net::close_socket(listener_);
      listener_ = net::kInvalidSocket;
    }
  }

  MockServer(const MockServer&) = delete;
  MockServer& operator=(const MockServer&) = delete;

  uint16_t port() const { return port_; }
  std::string url(const std::string& path = "/") const {
    return "http://127.0.0.1:" + std::to_string(port_) + path;
  }
  uint64_t requests_served() const { return served_.load(); }

private:
  void wake_accept() {
    const net::socket_t waker = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (!net::valid(waker)) return;
    // a full backlog makes bsd drop the SYN silently, so a blocking connect here would
    // wait out the whole tcp retry schedule with nobody left to drain the queue
    net::set_nonblocking(waker);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port_);
    ::connect(waker, reinterpret_cast<sockaddr*>(&address), sizeof(address));
    net::close_socket(waker);
  }

  void accept_loop() {
    while (running_) {
      const net::socket_t client = ::accept(listener_, nullptr, nullptr);
      if (!net::valid(client)) break;
      if (!running_) {
        net::close_socket(client);
        break;
      }
      {
        std::lock_guard<std::mutex> guard{queue_mutex_};
        queue_.push_back(client);
      }
      queue_ready_.notify_one();
    }
    running_ = false;
    queue_ready_.notify_all();
  }

  void handle_loop() {
    while (true) {
      net::socket_t client = net::kInvalidSocket;
      {
        std::unique_lock<std::mutex> guard{queue_mutex_};
        queue_ready_.wait(guard, [this] { return !queue_.empty() || !running_; });
        if (queue_.empty()) return;
        client = queue_.front();
        queue_.pop_front();
      }
      handle(client);
      net::close_socket(client);
    }
  }

  void handle(net::socket_t client) {
    net::set_nodelay(client);
    net::set_blocking(client);
    net::set_recv_timeout(client, 1000);

    int served_here = 0;
    std::vector<char> buffer(8192);
    std::string request;
    request.reserve(8192);

    while (running_) {
      request.clear();
      bool got_request = false;
      while (running_) {
        const long n = net::recv_bytes(client, buffer.data(), buffer.size());
        if (n <= 0) return;
        request.append(buffer.data(), static_cast<size_t>(n));
        if (request.find("\r\n\r\n") != std::string::npos) {
          got_request = true;
          break;
        }
      }
      if (!got_request) return;

      if (options_.close_before_response) return;
      if (options_.never_respond) {
        for (int i = 0; i < 50 && running_; ++i) {
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return;
      }

      if (options_.stall_after_responses > 0 &&
          served_.load() >= static_cast<uint64_t>(options_.stall_after_responses) &&
          !stalled_.exchange(true)) {
        std::unique_lock<std::shared_mutex> gate{stall_gate_};
        std::this_thread::sleep_for(std::chrono::milliseconds(options_.stall_ms));
      }
      std::shared_lock<std::shared_mutex> gate{stall_gate_};

      size_t written = 0;
      while (written < options_.response.size()) {
        const long n = net::send_bytes(client, options_.response.data() + written,
                                       options_.response.size() - written);
        if (n <= 0) return;
        written += static_cast<size_t>(n);
      }
      ++served_;
      ++served_here;

      if (options_.close_after_response) return;
      if (options_.responses_before_close > 0 && served_here >= options_.responses_before_close) {
        return;
      }
    }
  }

  static constexpr size_t kHandlerCount = 40;

  ServerOptions options_;
  net::socket_t listener_ = net::kInvalidSocket;
  uint16_t port_ = 0;
  std::atomic<bool> running_{true};
  std::atomic<uint64_t> served_{0};
  std::shared_mutex stall_gate_;
  std::atomic<bool> stalled_{false};

  std::mutex queue_mutex_;
  std::condition_variable queue_ready_;
  std::deque<net::socket_t> queue_;
  std::thread acceptor_;
  std::vector<std::thread> handlers_;
};

}
