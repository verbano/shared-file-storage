#pragma once

#include "shared_file_storage/client/remote_file.hpp"

#include <QByteArray>
#include <QIODevice>
#include <QString>
#include <QStringList>

namespace shared_file_storage::client::protocol {

struct ServerReply {
    bool ok{false};
    QString code;
    QString message;
    QString payload;
};

[[nodiscard]] QString makeCommand(QString verb, const QStringList& arguments = {});
[[nodiscard]] ServerReply parseReplyLine(const QByteArray& line);
[[nodiscard]] bool isProtocolSafeFileName(const QString& fileName);
[[nodiscard]] QString formatSize(quint64 bytes);

[[nodiscard]] bool writeLine(QIODevice& device, const QString& line, QString* errorMessage = nullptr);
[[nodiscard]] bool readLine(QIODevice& device, QByteArray* line, QString* errorMessage = nullptr, int timeoutMs = 30000);
[[nodiscard]] bool readExact(QIODevice& device, qsizetype byteCount, QByteArray* data, QString* errorMessage = nullptr, int timeoutMs = 30000);

[[nodiscard]] bool expectOk(
    QIODevice& device,
    ServerReply* reply,
    QString* errorMessage = nullptr,
    int timeoutMs = 30000
);

[[nodiscard]] bool readFileList(
    QIODevice& device,
    RemoteFileList* files,
    QString* errorMessage = nullptr,
    int timeoutMs = 30000
);

}  // namespace shared_file_storage::client::protocol
