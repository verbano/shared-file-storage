#include "shared_file_storage/server/net/protocol.hpp"

#include <gtest/gtest.h>

namespace {

using namespace shared_file_storage::server;

TEST(NetProtocolTest, ParseListCommand) {
    const auto command = net::protocol::parse_command_line("LIST");
    ASSERT_TRUE(command.has_value()) << command.error().message;
    EXPECT_EQ(command->kind, net::protocol::CommandKind::list);
    EXPECT_TRUE(command->args.empty());
}

TEST(NetProtocolTest, ParseUploadBeginCommand) {
    const auto command = net::protocol::parse_command_line("UPLOAD_BEGIN report.txt 1024 replace");
    ASSERT_TRUE(command.has_value()) << command.error().message;
    EXPECT_EQ(command->kind, net::protocol::CommandKind::upload_begin);
    ASSERT_EQ(command->args.size(), 3);
    EXPECT_EQ(command->args[0], "report.txt");
    EXPECT_EQ(command->args[1], "1024");
    EXPECT_EQ(command->args[2], "replace");
}

TEST(NetProtocolTest, ParseCommandIsCaseInsensitive) {
    const auto command = net::protocol::parse_command_line("dOwNlOaD_ChUnK 4096");
    ASSERT_TRUE(command.has_value()) << command.error().message;
    EXPECT_EQ(command->kind, net::protocol::CommandKind::download_chunk);
    ASSERT_EQ(command->args.size(), 1);
    EXPECT_EQ(command->args[0], "4096");
}

TEST(NetProtocolTest, ParseCommandHandlesExtraSpaces) {
    const auto command = net::protocol::parse_command_line("   EXISTS    alpha.txt   ");
    ASSERT_TRUE(command.has_value()) << command.error().message;
    EXPECT_EQ(command->kind, net::protocol::CommandKind::exists);
    ASSERT_EQ(command->args.size(), 1);
    EXPECT_EQ(command->args[0], "alpha.txt");
}

TEST(NetProtocolTest, ParseUploadChunkCommand) {
    const auto command = net::protocol::parse_command_line("UPLOAD_CHUNK 2048");
    ASSERT_TRUE(command.has_value()) << command.error().message;
    EXPECT_EQ(command->kind, net::protocol::CommandKind::upload_chunk);
    ASSERT_EQ(command->args.size(), 1);
    EXPECT_EQ(command->args[0], "2048");
}

TEST(NetProtocolTest, ParseDownloadBeginCommand) {
    const auto command = net::protocol::parse_command_line("DOWNLOAD_BEGIN movie.bin 128");
    ASSERT_TRUE(command.has_value()) << command.error().message;
    EXPECT_EQ(command->kind, net::protocol::CommandKind::download_begin);
    ASSERT_EQ(command->args.size(), 2);
    EXPECT_EQ(command->args[0], "movie.bin");
    EXPECT_EQ(command->args[1], "128");
}

TEST(NetProtocolTest, ParseCommandRejectsEmptyLine) {
    const auto command = net::protocol::parse_command_line("   ");
    ASSERT_FALSE(command.has_value());
    EXPECT_FALSE(command.error().message.empty());
}

TEST(NetProtocolTest, ParseCommandRejectsUnknownVerb) {
    const auto command = net::protocol::parse_command_line("NOPE");
    ASSERT_FALSE(command.has_value());
    EXPECT_FALSE(command.error().message.empty());
}

TEST(NetProtocolTest, ParseCommandRejectsInvalidArity) {
    const auto command = net::protocol::parse_command_line("DOWNLOAD_BEGIN only_name");
    ASSERT_FALSE(command.has_value());
    EXPECT_FALSE(command.error().message.empty());
}

TEST(NetProtocolTest, ParseCommandRejectsTooManyArguments) {
    const auto command = net::protocol::parse_command_line("PING now");
    ASSERT_FALSE(command.has_value());
    EXPECT_FALSE(command.error().message.empty());
}

}  // namespace
