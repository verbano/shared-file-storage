#pragma once

#include "shared_file_storage/server/domain/domain.hpp"
#include "shared_file_storage/server/service/file_storage_service.hpp"

#include <boost/asio.hpp>
#include <cstddef>
#include <string>

namespace shared_file_storage::server::net {

class TcpApiServer {
public:
    struct Config {
        std::string bind_address{"0.0.0.0"};
        std::uint16_t port{9090};
        std::size_t io_threads{0};
    };

    TcpApiServer(service::FileStorageService& storage_service, Config config);

    TcpApiServer(const TcpApiServer&) = delete;
    TcpApiServer& operator=(const TcpApiServer&) = delete;

    ~TcpApiServer();

    [[nodiscard]] domain::StorageExpected<void> run();
    void stop() noexcept;

private:
    class ClientSession;

    void start_accept();

    service::FileStorageService* storage_service_;
    Config config_;
    boost::asio::io_context io_context_;
    boost::asio::ip::tcp::acceptor acceptor_;
};

}  // namespace shared_file_storage::server::net
