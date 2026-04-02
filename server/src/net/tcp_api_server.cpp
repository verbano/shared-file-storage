#include "shared_file_storage/server/net/tcp_api_server.hpp"

#include "shared_file_storage/server/domain/storage_error.hpp"
#include "shared_file_storage/server/net/protocol.hpp"

#include <boost/asio.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace shared_file_storage::server::net {

namespace {

using domain::FileMetadata;
using domain::FileName;
using domain::OverwriteMode;
using domain::StorageError;
using domain::StorageErrorCode;
using domain::StorageExpected;
using domain::UploadRequest;
using protocol::CommandKind;
using protocol::ParsedCommand;

std::string trim_crlf(std::string value) {
    while (!value.empty() && (value.back() == '\r' || value.back() == '\n')) {
        value.pop_back();
    }
    return value;
}

std::string sanitize_message(std::string message) {
    std::replace(message.begin(), message.end(), '\n', ' ');
    std::replace(message.begin(), message.end(), '\r', ' ');
    return message;
}

std::string ok_line(const std::string_view payload = "") {
    if (payload.empty()) {
        return "OK\n";
    }
    return "OK " + std::string(payload) + "\n";
}

std::string err_line(const std::string_view code, const std::string_view message) {
    return "ERR " + std::string(code) + " " + sanitize_message(std::string(message)) + "\n";
}

std::string err_line(const StorageError& error) {
    return err_line(domain::to_string(error.code()), error.what());
}

std::string data_header(const std::size_t size) {
    return "DATA " + std::to_string(size) + "\n";
}

StorageExpected<std::uint64_t> parse_u64(const std::string_view token, const std::string_view field_name) {
    try {
        std::size_t consumed = 0;
        const auto value = std::stoull(std::string(token), &consumed);
        if (consumed != token.size()) {
            return std::unexpected(StorageError(
                StorageErrorCode::invalid_offset,
                "Invalid numeric value for field " + std::string(field_name) + "."
            ));
        }
        return value;
    } catch (...) {
        return std::unexpected(StorageError(
            StorageErrorCode::invalid_offset,
            "Invalid numeric value for field " + std::string(field_name) + "."
        ));
    }
}

StorageExpected<OverwriteMode> parse_overwrite_mode(const std::string_view token) {
    if (token == "reject") {
        return OverwriteMode::reject_existing;
    }
    if (token == "replace") {
        return OverwriteMode::replace_existing;
    }

    return std::unexpected(StorageError(
        StorageErrorCode::overwrite_confirmation_required,
        "Overwrite mode must be either reject or replace."
    ));
}

std::int64_t to_unix_millis(const domain::FileTimestamp timestamp) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(timestamp.time_since_epoch()).count();
}

}  // namespace

class TcpApiServer::ClientSession final : public std::enable_shared_from_this<ClientSession> {
public:
    ClientSession(boost::asio::ip::tcp::socket socket, service::FileStorageService& storage_service)
        : socket_(std::move(socket)),
          storage_service_(&storage_service) {
    }

    void start() {
        read_next_command();
    }

private:
    void read_next_command() {
        auto self = shared_from_this();
        boost::asio::async_read_until(
            socket_,
            boost::asio::dynamic_buffer(incoming_),
            '\n',
            [self](const boost::system::error_code& error, const std::size_t /*bytes_transferred*/) {
                if (error) {
                    self->close();
                    return;
                }
                self->handle_command_line();
            }
        );
    }

    void handle_command_line() {
        const auto delimiter = incoming_.find('\n');
        if (delimiter == std::string::npos) {
            write_text_and_continue(err_line("protocol_error", "Malformed command line."));
            return;
        }

        std::string command_line = incoming_.substr(0, delimiter);
        incoming_.erase(0, delimiter + 1);
        command_line = trim_crlf(std::move(command_line));

        const auto parsed = protocol::parse_command_line(command_line);
        if (!parsed) {
            write_text_and_continue(err_line("protocol_error", parsed.error().message));
            return;
        }

        execute_command(parsed.value());
    }

    void execute_command(const ParsedCommand& command) {
        switch (command.kind) {
            case CommandKind::ping:
                handle_ping();
                return;
            case CommandKind::list:
                handle_list();
                return;
            case CommandKind::exists:
                handle_exists(command.args[0]);
                return;
            case CommandKind::stat:
                handle_stat(command.args[0]);
                return;
            case CommandKind::delete_file:
                handle_delete(command.args[0]);
                return;
            case CommandKind::upload_begin:
                handle_upload_begin(command.args[0], command.args[1], command.args[2], false);
                return;
            case CommandKind::upload_resume:
                handle_upload_begin(command.args[0], command.args[1], command.args[2], true);
                return;
            case CommandKind::upload_chunk:
                handle_upload_chunk(command.args[0]);
                return;
            case CommandKind::upload_commit:
                handle_upload_commit();
                return;
            case CommandKind::upload_cancel:
                handle_upload_cancel();
                return;
            case CommandKind::download_begin:
                handle_download_begin(command.args[0], command.args[1]);
                return;
            case CommandKind::download_chunk:
                handle_download_chunk(command.args[0]);
                return;
            case CommandKind::download_end:
                handle_download_end();
                return;
            case CommandKind::quit:
                handle_quit();
                return;
        }
    }

    void handle_ping() {
        write_text_and_continue(ok_line("PONG"));
    }

    void handle_list() {
        const auto files = storage_service_->list_files();
        if (!files) {
            write_text_and_continue(err_line(files.error()));
            return;
        }

        std::string response = "OK " + std::to_string(files->size()) + "\n";
        for (const auto& file : files.value()) {
            response += "FILE " + file.name.value() + " " + std::to_string(file.size_bytes) + " " +
                        std::to_string(to_unix_millis(file.last_modified_at)) + "\n";
        }
        response += "END\n";

        write_text_and_continue(response);
    }

    void handle_exists(const std::string_view raw_name) {
        auto file_name = make_file_name(raw_name);
        if (!file_name) {
            write_text_and_continue(err_line(file_name.error()));
            return;
        }

        const auto exists = storage_service_->file_exists(file_name.value());
        if (!exists) {
            write_text_and_continue(err_line(exists.error()));
            return;
        }

        write_text_and_continue(ok_line(exists.value() ? "1" : "0"));
    }

    void handle_stat(const std::string_view raw_name) {
        auto file_name = make_file_name(raw_name);
        if (!file_name) {
            write_text_and_continue(err_line(file_name.error()));
            return;
        }

        const auto metadata = storage_service_->get_file_metadata(file_name.value());
        if (!metadata) {
            write_text_and_continue(err_line(metadata.error()));
            return;
        }

        write_text_and_continue(ok_line(
            std::to_string(metadata->size_bytes) + " " + std::to_string(to_unix_millis(metadata->last_modified_at))
        ));
    }

    void handle_delete(const std::string_view raw_name) {
        auto file_name = make_file_name(raw_name);
        if (!file_name) {
            write_text_and_continue(err_line(file_name.error()));
            return;
        }

        const auto deleted = storage_service_->delete_file(file_name.value());
        if (!deleted) {
            write_text_and_continue(err_line(deleted.error()));
            return;
        }

        write_text_and_continue(ok_line());
    }

    void handle_upload_begin(
        const std::string_view raw_name,
        const std::string_view raw_size,
        const std::string_view raw_mode,
        const bool resume
    ) {
        if (upload_.has_value()) {
            write_text_and_continue(err_line("protocol_error", "Upload session is already active."));
            return;
        }

        auto file_name = make_file_name(raw_name);
        if (!file_name) {
            write_text_and_continue(err_line(file_name.error()));
            return;
        }

        const auto file_size = parse_u64(raw_size, "total_size_bytes");
        if (!file_size) {
            write_text_and_continue(err_line(file_size.error()));
            return;
        }

        const auto mode = parse_overwrite_mode(raw_mode);
        if (!mode) {
            write_text_and_continue(err_line(mode.error()));
            return;
        }

        UploadRequest request{
            .file_name = std::move(file_name.value()),
            .total_size_bytes = file_size.value(),
            .overwrite_mode = mode.value(),
        };

        auto upload = resume ? storage_service_->resume_upload(request) : storage_service_->begin_upload(request);
        if (!upload) {
            write_text_and_continue(err_line(upload.error()));
            return;
        }

        upload_.emplace(std::move(upload.value()));
        write_text_and_continue(ok_line(std::to_string(upload_->session().committed_bytes)));
    }

    void handle_upload_chunk(const std::string_view raw_chunk_size) {
        if (!upload_.has_value()) {
            write_text_and_continue(err_line("protocol_error", "No active upload session."));
            return;
        }

        const auto chunk_size = parse_u64(raw_chunk_size, "chunk_size");
        if (!chunk_size) {
            write_text_and_continue(err_line(chunk_size.error()));
            return;
        }

        if (chunk_size.value() > std::numeric_limits<std::size_t>::max()) {
            write_text_and_continue(err_line("invalid_file_size", "Chunk size is too large for this server build."));
            return;
        }

        const auto safe_chunk_size = static_cast<std::size_t>(chunk_size.value());
        write_text(ok_line("READY"), [self = shared_from_this(), safe_chunk_size](const boost::system::error_code& error) {
            if (error) {
                self->close();
                return;
            }

            self->read_exact_bytes(safe_chunk_size, [self](const boost::system::error_code& read_error, std::vector<std::byte> chunk) {
                if (read_error) {
                    self->close();
                    return;
                }

                auto write_result = self->upload_->write_chunk(chunk);
                if (!write_result) {
                    self->write_text_and_continue(err_line(write_result.error()));
                    return;
                }

                self->write_text_and_continue(ok_line(std::to_string(self->upload_->session().committed_bytes)));
            });
        });
    }

    void handle_upload_commit() {
        if (!upload_.has_value()) {
            write_text_and_continue(err_line("protocol_error", "No active upload session."));
            return;
        }

        auto metadata = upload_->commit();
        if (!metadata) {
            write_text_and_continue(err_line(metadata.error()));
            return;
        }

        upload_.reset();
        write_text_and_continue(ok_line(
            std::to_string(metadata->size_bytes) + " " + std::to_string(to_unix_millis(metadata->last_modified_at))
        ));
    }

    void handle_upload_cancel() {
        if (!upload_.has_value()) {
            write_text_and_continue(ok_line());
            return;
        }

        auto canceled = upload_->cancel();
        if (!canceled) {
            write_text_and_continue(err_line(canceled.error()));
            return;
        }

        upload_.reset();
        write_text_and_continue(ok_line());
    }

    void handle_download_begin(const std::string_view raw_name, const std::string_view raw_offset) {
        if (download_.has_value()) {
            write_text_and_continue(err_line("protocol_error", "Download session is already active."));
            return;
        }

        auto file_name = make_file_name(raw_name);
        if (!file_name) {
            write_text_and_continue(err_line(file_name.error()));
            return;
        }

        const auto offset = parse_u64(raw_offset, "offset");
        if (!offset) {
            write_text_and_continue(err_line(offset.error()));
            return;
        }

        auto download = storage_service_->open_download(file_name.value(), offset.value());
        if (!download) {
            write_text_and_continue(err_line(download.error()));
            return;
        }

        const auto session = download->session();
        download_.emplace(std::move(download.value()));
        write_text_and_continue(ok_line(std::to_string(session.total_size_bytes) + " " + std::to_string(session.next_offset)));
    }

    void handle_download_chunk(const std::string_view raw_max_bytes) {
        if (!download_.has_value()) {
            write_text_and_continue(err_line("protocol_error", "No active download session."));
            return;
        }

        const auto max_bytes = parse_u64(raw_max_bytes, "max_bytes");
        if (!max_bytes) {
            write_text_and_continue(err_line(max_bytes.error()));
            return;
        }

        auto chunk = download_->read_next(static_cast<std::size_t>(max_bytes.value()));
        if (!chunk) {
            write_text_and_continue(err_line(chunk.error()));
            return;
        }

        std::string header = data_header(chunk->size());
        std::vector<char> packet;
        packet.reserve(header.size() + chunk->size());
        packet.insert(packet.end(), header.begin(), header.end());
        for (const auto byte_value : chunk.value()) {
            packet.push_back(static_cast<char>(byte_value));
        }

        write_binary_and_continue(std::move(packet));
    }

    void handle_download_end() {
        download_.reset();
        write_text_and_continue(ok_line());
    }

    void handle_quit() {
        write_text(ok_line("BYE"), [self = shared_from_this()](const boost::system::error_code& error) {
            if (error) {
                self->close();
                return;
            }
            self->close();
        });
    }

    template <typename Handler>
    void read_exact_bytes(const std::size_t byte_count, Handler&& handler) {
        std::vector<std::byte> result(byte_count);
        std::size_t consumed = 0;

        if (!incoming_.empty()) {
            consumed = std::min(byte_count, incoming_.size());
            for (std::size_t index = 0; index < consumed; ++index) {
                result[index] = static_cast<std::byte>(incoming_[index]);
            }
            incoming_.erase(0, consumed);
        }

        if (consumed == byte_count) {
            boost::asio::post(socket_.get_executor(), [handler = std::forward<Handler>(handler), result = std::move(result)]() mutable {
                handler(boost::system::error_code{}, std::move(result));
            });
            return;
        }

        auto shared_result = std::make_shared<std::vector<std::byte>>(std::move(result));
        auto self = shared_from_this();
        boost::asio::async_read(
            socket_,
            boost::asio::buffer(shared_result->data() + consumed, byte_count - consumed),
            [self, shared_result, handler = std::forward<Handler>(handler)](
                const boost::system::error_code& error,
                const std::size_t /*bytes_transferred*/
            ) mutable {
                handler(error, std::move(*shared_result));
            }
        );
    }

    void write_text_and_continue(const std::string& payload) {
        write_text(payload, [self = shared_from_this()](const boost::system::error_code& error) {
            if (error) {
                self->close();
                return;
            }
            self->read_next_command();
        });
    }

    template <typename Handler>
    void write_text(const std::string& payload, Handler&& handler) {
        auto packet = std::make_shared<std::string>(payload);
        boost::asio::async_write(
            socket_,
            boost::asio::buffer(*packet),
            [packet, handler = std::forward<Handler>(handler)](
                const boost::system::error_code& error,
                const std::size_t /*bytes_transferred*/
            ) mutable {
                handler(error);
            }
        );
    }

    void write_binary_and_continue(std::vector<char> payload) {
        auto packet = std::make_shared<std::vector<char>>(std::move(payload));
        auto self = shared_from_this();
        boost::asio::async_write(
            socket_,
            boost::asio::buffer(*packet),
            [self, packet](const boost::system::error_code& error, const std::size_t /*bytes_transferred*/) {
                if (error) {
                    self->close();
                    return;
                }
                self->read_next_command();
            }
        );
    }

    static StorageExpected<FileName> make_file_name(const std::string_view raw_name) {
        try {
            return FileName(std::string(raw_name));
        } catch (const StorageError& error) {
            return std::unexpected(error);
        }
    }

    void close() {
        boost::system::error_code ignored_error;
        socket_.shutdown(boost::asio::ip::tcp::socket::shutdown_both, ignored_error);
        socket_.close(ignored_error);
    }

    boost::asio::ip::tcp::socket socket_;
    service::FileStorageService* storage_service_;
    std::string incoming_;
    std::optional<service::FileStorageService::UploadOperation> upload_;
    std::optional<service::FileStorageService::DownloadOperation> download_;
};

TcpApiServer::TcpApiServer(service::FileStorageService& storage_service, Config config)
    : storage_service_(&storage_service),
      config_(std::move(config)),
      io_context_(),
      acceptor_(io_context_) {
}

TcpApiServer::~TcpApiServer() {
    stop();
}

StorageExpected<void> TcpApiServer::run() {
    try {
        const auto endpoint = boost::asio::ip::tcp::endpoint(
            boost::asio::ip::make_address(config_.bind_address),
            config_.port
        );

        acceptor_.open(endpoint.protocol());
        acceptor_.set_option(boost::asio::socket_base::reuse_address(true));
        acceptor_.bind(endpoint);
        acceptor_.listen(boost::asio::socket_base::max_listen_connections);
    } catch (const std::exception& exception) {
        return std::unexpected(StorageError(
            StorageErrorCode::io_failure,
            "Failed to initialize TCP server: " + std::string(exception.what())
        ));
    }

    start_accept();

    boost::asio::signal_set signals(io_context_, SIGINT, SIGTERM);
    signals.async_wait([this](const boost::system::error_code&, const int) {
        stop();
    });

    const std::size_t thread_count = config_.io_threads == 0
                                         ? std::max<std::size_t>(1, std::thread::hardware_concurrency())
                                         : config_.io_threads;

    std::vector<std::jthread> workers;
    workers.reserve(thread_count > 0 ? thread_count - 1 : 0);
    for (std::size_t index = 1; index < thread_count; ++index) {
        workers.emplace_back([this] {
            io_context_.run();
        });
    }

    io_context_.run();
    io_context_.restart();
    return {};
}

void TcpApiServer::stop() noexcept {
    boost::system::error_code ignored_error;
    acceptor_.close(ignored_error);
    io_context_.stop();
}

void TcpApiServer::start_accept() {
    acceptor_.async_accept([this](const boost::system::error_code& error, boost::asio::ip::tcp::socket socket) {
        if (!error) {
            std::make_shared<ClientSession>(std::move(socket), *storage_service_)->start();
        }

        if (acceptor_.is_open()) {
            start_accept();
        }
    });
}

}  // namespace shared_file_storage::server::net
