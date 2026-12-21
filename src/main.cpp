#include "server/session.hpp"
#include "server/startup.hpp"

#include <algorithm>
#include <csignal>
#include <iostream>
#include <unistd.h>

namespace {
volatile std::sig_atomic_t stop_requested = 0;
void request_stop(int) {
    stop_requested = 1;
}
} // namespace

int main(int argc, char **argv) {
    using namespace sura_server;
    try {
        const auto config = parse_args(argc, argv);
        auto server = initialize_server(config);
        net::io_context ioc(2);
        const auto address = net::ip::make_address(config.bind_address);
        tcp::acceptor acceptor(ioc, {address, config.port});
        acceptor.non_blocking(true);
        auto work_guard = net::make_work_guard(ioc);
        std::vector<std::weak_ptr<Session>> sessions;
        std::vector<std::thread> io_threads;
        io_threads.emplace_back([&ioc] { ioc.run(); });
        io_threads.emplace_back([&ioc] { ioc.run(); });
        std::signal(SIGINT, request_stop);
        std::signal(SIGTERM, request_stop);
        std::cerr << "sura-server " << (server->ready ? "ready" : "not_ready")
                  << " protocol=1 listen=" << address.to_string() << ':' << config.port
                  << " websocket=/v1/tts catalog=/v1/catalog backend="
                  << (config.runtime.backend == Backend::blas ? "blas" : "cpu")
                  << " reference_conditioning=" << server->reference_conditioning << '\n';

        while (!stop_requested && !restart_requested.load(std::memory_order_relaxed)) {
            beast::error_code ec;
            tcp::socket socket(ioc);
            acceptor.accept(socket, ec);
            if (ec == net::error::would_block || ec == net::error::try_again) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }
            if (ec)
                throw beast::system_error(ec);
            if (server->connections.load(std::memory_order_relaxed) >= kMaxConnections) {
                socket.shutdown(tcp::socket::shutdown_both, ec);
                socket.close(ec);
                continue;
            }
            socket.set_option(net::socket_base::send_buffer_size(kSocketSendBufferBytes), ec);
            if (ec) {
                socket.close(ec);
                continue;
            }
            server->connections.fetch_add(1, std::memory_order_relaxed);
            auto session = std::make_shared<Session>(std::move(socket), server, ioc);
            sessions.push_back(session);
            session->start();
            if (sessions.size() > 128) {
                sessions.erase(std::remove_if(sessions.begin(), sessions.end(),
                                              [](const auto & weak) { return weak.expired(); }),
                               sessions.end());
            }
        }
        const bool restart = restart_requested.load(std::memory_order_relaxed);
        if (restart)
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        acceptor.close();
        for (auto & weak : sessions)
            if (auto session = weak.lock())
                session->shutdown();
        while (server->connections.load(std::memory_order_relaxed) != 0 ||
               server->active_workers.load(std::memory_order_relaxed) != 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        work_guard.reset();
        ioc.stop();
        for (auto & thread : io_threads)
            thread.join();
        if (restart) {
            std::cerr << "sura-server restarting with current configuration\n";
            std::vector<std::string> arguments;
            for (int i = 0; i < argc; ++i)
                arguments.emplace_back(argv[i]);
            {
                std::lock_guard<std::mutex> lock(restart_args_mutex);
                arguments.insert(arguments.end(), restart_args.begin(), restart_args.end());
            }
            std::vector<char *> raw_arguments;
            for (auto & argument : arguments)
                raw_arguments.push_back(argument.data());
            raw_arguments.push_back(nullptr);
            execv("/proc/self/exe", raw_arguments.data());
            std::cerr << "sura-server restart failed: execv returned\n";
            return 3;
        }
        return 0;
    } catch (const std::exception & exception) {
        std::cerr << "sura-server startup error: " << exception.what() << '\n';
        return 2;
    }
}
