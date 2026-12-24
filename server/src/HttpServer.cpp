#include "remote/server/HttpServer.h"

#include <boost/asio.hpp>
#include <boost/asio/thread_pool.hpp>
#include <boost/beast.hpp>

#include <atomic>
#include <chrono>
#include <csignal>
#include <iostream>
#include <thread>

namespace remote::server {
namespace {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
using tcp = asio::ip::tcp;

std::atomic_bool stopRequested = false;

void requestStop(int) {
    stopRequested.store(true, std::memory_order_relaxed);
}

std::string clientAddress(const http::request<http::string_body> &request,
                          const tcp::endpoint &peer) {
    // The application port is private to the Compose network, so its only
    // caller is our Caddy gateway. Caddy replaces untrusted client-supplied
    // forwarding headers before proxying the request.
    if (const auto forwarded = request.find("X-Forwarded-For"); forwarded != request.end()) {
        std::string value(forwarded->value());
        if (const auto comma = value.find(','); comma != std::string::npos)
            value.resize(comma);
        const auto first = value.find_first_not_of(" \t");
        const auto last = value.find_last_not_of(" \t");
        if (first != std::string::npos) {
            value = value.substr(first, last - first + 1);
            beast::error_code addressError;
            asio::ip::make_address(value, addressError);
            if (!addressError)
                return value;
        }
    }
    return peer.address().to_string();
}

void serveConnection(tcp::socket socket, ApiService &api) {
    try {
        beast::tcp_stream stream(std::move(socket));
        stream.expires_after(std::chrono::seconds(15));
        beast::flat_buffer buffer;
        http::request_parser<http::string_body> parser;
        // Signed SDP descriptions are bounded to 64 KiB by the API layer.
        // Leave room for JSON escaping, keys and initial ICE candidates.
        parser.body_limit(128 * 1024);
        beast::error_code error;
        http::read(stream, buffer, parser, error);
        if (error)
            return;

        auto request = parser.release();
        const auto endpoint = stream.socket().remote_endpoint(error);
        const std::string remoteAddress =
            error ? std::string("unknown") : clientAddress(request, endpoint);

        ApiRequest apiRequest;
        apiRequest.method = std::string(request.method_string());
        apiRequest.target = std::string(request.target());
        apiRequest.body = std::move(request.body());
        if (const auto authorization = request.find(http::field::authorization);
            authorization != request.end()) {
            apiRequest.authorization = std::string(authorization->value());
        }
        apiRequest.remoteAddress = remoteAddress;

        const ApiResponse apiResponse = api.handle(std::move(apiRequest));
        http::response<http::string_body> response(static_cast<http::status>(apiResponse.status),
                                                   request.version());
        response.set(http::field::server, "remote-self-hosted/0.1");
        response.set(http::field::content_type, "application/json; charset=utf-8");
        response.set("X-Content-Type-Options", "nosniff");
        response.set(http::field::cache_control, "no-store");
        response.keep_alive(false);
        response.body() = apiResponse.body;
        response.prepare_payload();
        http::write(stream, response, error);
        stream.socket().shutdown(tcp::socket::shutdown_both, error);
    } catch (const std::exception &exception) {
        std::cerr << "Request failed: " << exception.what() << '\n';
    }
}

} // namespace

HttpServer::HttpServer(Config config, ApiService &api) : m_config(std::move(config)), m_api(api) {}

int HttpServer::run() {
    stopRequested.store(false, std::memory_order_relaxed);
    std::signal(SIGINT, requestStop);
    std::signal(SIGTERM, requestStop);

    asio::io_context context;
    const auto address = asio::ip::make_address(m_config.bindAddress);
    tcp::acceptor acceptor(context, tcp::endpoint(address, m_config.port));
    acceptor.non_blocking(true);
    asio::thread_pool workers(m_config.workerThreads);

    std::cout << "PlaDesk server listening on " << m_config.bindAddress << ':' << m_config.port
              << " behind the HTTPS gateway\n";
    while (!stopRequested.load(std::memory_order_relaxed)) {
        tcp::socket socket(context);
        beast::error_code error;
        acceptor.accept(socket, error);
        if (error == asio::error::would_block || error == asio::error::try_again) {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            continue;
        }
        if (error) {
            std::cerr << "Accept failed: " << error.message() << '\n';
            continue;
        }
        asio::post(workers, [socket = std::move(socket), &api = m_api]() mutable {
            serveConnection(std::move(socket), api);
        });
    }

    workers.join();
    return 0;
}

} // namespace remote::server
