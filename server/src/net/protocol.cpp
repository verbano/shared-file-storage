#include "shared_file_storage/server/net/protocol.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>

namespace shared_file_storage::server::net::protocol {

namespace {

std::string uppercase(std::string_view value) {
    std::string result(value);
    std::transform(result.begin(), result.end(), result.begin(), [](const unsigned char symbol) {
        return static_cast<char>(std::toupper(symbol));
    });
    return result;
}

std::vector<std::string> split_tokens(std::string_view line) {
    std::istringstream input{std::string(line)};
    std::vector<std::string> tokens;
    std::string token;
    while (input >> token) {
        tokens.push_back(std::move(token));
    }
    return tokens;
}

ParseResult make_arity_error(const std::string_view command_name, const std::size_t expected_count, const std::size_t actual_count) {
    return std::unexpected(ParseError{
        .message = "Invalid arity for command " + std::string(command_name) + ": expected " + std::to_string(expected_count) +
                   ", got " + std::to_string(actual_count) + ".",
    });
}

ParseResult make_unknown_command_error(const std::string_view command_name) {
    return std::unexpected(ParseError{
        .message = "Unknown command: " + std::string(command_name) + ".",
    });
}

}  // namespace

ParseResult parse_command_line(const std::string_view line) {
    const auto tokens = split_tokens(line);
    if (tokens.empty()) {
        return std::unexpected(ParseError{
            .message = "Empty command line.",
        });
    }

    static const std::unordered_map<std::string, CommandKind> commands = {
        {"PING", CommandKind::ping},
        {"LIST", CommandKind::list},
        {"EXISTS", CommandKind::exists},
        {"STAT", CommandKind::stat},
        {"DELETE", CommandKind::delete_file},
        {"UPLOAD_BEGIN", CommandKind::upload_begin},
        {"UPLOAD_RESUME", CommandKind::upload_resume},
        {"UPLOAD_CHUNK", CommandKind::upload_chunk},
        {"UPLOAD_COMMIT", CommandKind::upload_commit},
        {"UPLOAD_CANCEL", CommandKind::upload_cancel},
        {"DOWNLOAD_BEGIN", CommandKind::download_begin},
        {"DOWNLOAD_CHUNK", CommandKind::download_chunk},
        {"DOWNLOAD_END", CommandKind::download_end},
        {"QUIT", CommandKind::quit},
    };

    const auto command_name = uppercase(tokens.front());
    const auto command_it = commands.find(command_name);
    if (command_it == commands.end()) {
        return make_unknown_command_error(command_name);
    }

    const auto argument_count = tokens.size() - 1;
    std::size_t expected_arguments = 0;
    switch (command_it->second) {
        case CommandKind::ping:
        case CommandKind::list:
        case CommandKind::upload_commit:
        case CommandKind::upload_cancel:
        case CommandKind::download_end:
        case CommandKind::quit:
            expected_arguments = 0;
            break;
        case CommandKind::exists:
        case CommandKind::stat:
        case CommandKind::delete_file:
        case CommandKind::upload_chunk:
        case CommandKind::download_chunk:
            expected_arguments = 1;
            break;
        case CommandKind::download_begin:
            expected_arguments = 2;
            break;
        case CommandKind::upload_begin:
        case CommandKind::upload_resume:
            expected_arguments = 3;
            break;
    }

    if (argument_count != expected_arguments) {
        return make_arity_error(command_name, expected_arguments, argument_count);
    }

    std::vector<std::string> arguments;
    arguments.reserve(argument_count);
    for (std::size_t index = 1; index < tokens.size(); ++index) {
        arguments.push_back(tokens[index]);
    }

    return ParsedCommand{
        .kind = command_it->second,
        .args = std::move(arguments),
    };
}

}  // namespace shared_file_storage::server::net::protocol
