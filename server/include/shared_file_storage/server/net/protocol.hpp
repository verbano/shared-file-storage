#pragma once

#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace shared_file_storage::server::net::protocol {

enum class CommandKind {
    ping,
    list,
    exists,
    stat,
    delete_file,
    upload_begin,
    upload_resume,
    upload_chunk,
    upload_commit,
    upload_cancel,
    download_begin,
    download_chunk,
    download_end,
    quit,
};

struct ParsedCommand {
    CommandKind kind;
    std::vector<std::string> args;
};

struct ParseError {
    std::string message;
};

using ParseResult = std::expected<ParsedCommand, ParseError>;

[[nodiscard]] ParseResult parse_command_line(std::string_view line);

}  // namespace shared_file_storage::server::net::protocol
