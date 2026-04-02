#include "shared_file_storage/server/net/tcp_api_server.hpp"
#include "shared_file_storage/server/service/file_storage_service.hpp"
#include "shared_file_storage/server/storage/filesystem_storage_backend.hpp"
#include "shared_file_storage/server/sync/file_state_manager.hpp"

#include <gtest/gtest.h>

#include <boost/asio.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace {

using namespace shared_file_storage::server;

class TempDirectory {
public:
    TempDirectory() {
        const auto suffix = random_suffix();
        path_ = std::filesystem::temp_directory_path() / ("shared-file-storage-net-tests-" + suffix);
        std::filesystem::create_directories(path_);
    }

    ~TempDirectory() {
        std::error_code error_code;
        std::filesystem::remove_all(path_, error_code);
    }

    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return path_;
    }

private:
    static std::string random_suffix() {
        std::random_device device;
        std::mt19937_64 generator(device());
        std::uniform_int_distribution<unsigned long long> distribution;
        return std::to_string(distribution(generator));
    }

    std::filesystem::path path_;
};

class TcpTextClient {
public:
    explicit TcpTextClient(const std::uint16_t port)
        : socket_(io_context_) {
        boost::asio::ip::tcp::resolver resolver(io_context_);
        const auto endpoints = resolver.resolve("127.0.0.1", std::to_string(port));
        boost::asio::connect(socket_, endpoints);
    }

    ~TcpTextClient() {
        boost::system::error_code ignored_error;
        socket_.shutdown(boost::asio::ip::tcp::socket::shutdown_both, ignored_error);
        socket_.close(ignored_error);
    }

    void write_line(const std::string& line) {
        boost::asio::write(socket_, boost::asio::buffer(line));
    }

    void write_bytes(const std::vector<std::byte>& bytes) {
        if (bytes.empty()) {
            return;
        }
        boost::asio::write(socket_, boost::asio::buffer(bytes.data(), bytes.size()));
    }

    [[nodiscard]] std::string read_line() {
        boost::asio::read_until(socket_, boost::asio::dynamic_buffer(incoming_), '\n');
        const auto delimiter = incoming_.find('\n');
        std::string line = incoming_.substr(0, delimiter);
        incoming_.erase(0, delimiter + 1);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        return line;
    }

    [[nodiscard]] std::vector<std::byte> read_exact(const std::size_t size) {
        std::vector<std::byte> result(size);
        std::size_t copied = 0;
        if (!incoming_.empty()) {
            copied = std::min(size, incoming_.size());
            for (std::size_t i = 0; i < copied; ++i) {
                result[i] = static_cast<std::byte>(incoming_[i]);
            }
            incoming_.erase(0, copied);
        }

        if (copied < size) {
            boost::asio::read(socket_, boost::asio::buffer(result.data() + copied, size - copied));
        }
        return result;
    }

private:
    boost::asio::io_context io_context_;
    boost::asio::ip::tcp::socket socket_;
    std::string incoming_;
};

std::vector<std::byte> bytes_from_string(const std::string& value) {
    std::vector<std::byte> result(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        result[i] = static_cast<std::byte>(value[i]);
    }
    return result;
}

std::string string_from_bytes(const std::vector<std::byte>& value) {
    std::string result(value.size(), '\0');
    for (std::size_t i = 0; i < value.size(); ++i) {
        result[i] = static_cast<char>(value[i]);
    }
    return result;
}

std::uint16_t pick_free_port() {
    boost::asio::io_context io_context;
    boost::asio::ip::tcp::acceptor acceptor(io_context, boost::asio::ip::tcp::endpoint(boost::asio::ip::tcp::v4(), 0));
    const auto port = acceptor.local_endpoint().port();
    boost::system::error_code ignored_error;
    acceptor.close(ignored_error);
    return port;
}

bool wait_until_server_ready(const std::uint16_t port) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < deadline) {
        try {
            TcpTextClient probe(port);
            probe.write_line("PING\n");
            if (probe.read_line() == "OK PONG") {
                return true;
            }
        } catch (...) {
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    return false;
}

class NetIntegrationTest : public ::testing::Test {
protected:
    NetIntegrationTest()
        : backend_(storage::FilesystemStorageConfig{
              .root_directory = temp_directory_.path(),
          }),
          storage_service_(
              backend_,
              state_manager_,
              service::FileStorageServiceConfig{
                  .quota = domain::StorageQuota{.max_size_bytes = 1024 * 1024},
              }
          ),
          port_(pick_free_port()),
          server_(
              storage_service_,
              net::TcpApiServer::Config{
                  .bind_address = "127.0.0.1",
                  .port = port_,
                  .io_threads = 2,
              }
          ) {
    }

    void SetUp() override {
        server_thread_ = std::jthread([this] {
            const auto result = server_.run();
            if (!result) {
                failure_message_ = result.error().what();
            }
        });

        ASSERT_TRUE(wait_until_server_ready(port_)) << "Server failed to start in time. " << failure_message_;
    }

    void TearDown() override {
        server_.stop();
        if (server_thread_.joinable()) {
            server_thread_.join();
        }
    }

    [[nodiscard]] std::uint16_t port() const noexcept {
        return port_;
    }

private:
    TempDirectory temp_directory_;
    storage::FilesystemStorageBackend backend_;
    sync::FileStateManager state_manager_;
    service::FileStorageService storage_service_;
    std::uint16_t port_;
    net::TcpApiServer server_;
    std::jthread server_thread_;
    std::string failure_message_;
};

TEST_F(NetIntegrationTest, PingAndListEmptyStorage) {
    TcpTextClient client(port());

    client.write_line("PING\n");
    EXPECT_EQ(client.read_line(), "OK PONG");

    client.write_line("LIST\n");
    EXPECT_EQ(client.read_line(), "OK 0");
    EXPECT_EQ(client.read_line(), "END");
}

TEST_F(NetIntegrationTest, UploadAndDownloadRoundTrip) {
    TcpTextClient client(port());
    const auto payload = bytes_from_string("hello-net");

    client.write_line("UPLOAD_BEGIN alpha.txt 9 reject\n");
    EXPECT_EQ(client.read_line(), "OK 0");

    client.write_line("UPLOAD_CHUNK 9\n");
    EXPECT_EQ(client.read_line(), "OK READY");
    client.write_bytes(payload);
    EXPECT_EQ(client.read_line(), "OK 9");

    client.write_line("UPLOAD_COMMIT\n");
    const auto commit_response = client.read_line();
    EXPECT_EQ(commit_response.rfind("OK 9 ", 0), 0);

    client.write_line("DOWNLOAD_BEGIN alpha.txt 0\n");
    EXPECT_EQ(client.read_line(), "OK 9 0");

    client.write_line("DOWNLOAD_CHUNK 32\n");
    EXPECT_EQ(client.read_line(), "DATA 9");
    EXPECT_EQ(string_from_bytes(client.read_exact(9)), "hello-net");
}

TEST_F(NetIntegrationTest, UnknownCommandReturnsProtocolError) {
    TcpTextClient client(port());
    client.write_line("NOPE\n");
    const auto response = client.read_line();
    EXPECT_EQ(response.rfind("ERR protocol_error ", 0), 0);
}

TEST_F(NetIntegrationTest, UploadChunkWithoutSessionReturnsProtocolError) {
    TcpTextClient client(port());
    client.write_line("UPLOAD_CHUNK 4\n");
    const auto response = client.read_line();
    EXPECT_EQ(response.rfind("ERR protocol_error ", 0), 0);
}

TEST_F(NetIntegrationTest, DownloadMissingFileReturnsNotFound) {
    TcpTextClient client(port());
    client.write_line("DOWNLOAD_BEGIN missing.txt 0\n");
    const auto response = client.read_line();
    EXPECT_EQ(response.rfind("ERR file_not_found ", 0), 0);
}

}  // namespace
