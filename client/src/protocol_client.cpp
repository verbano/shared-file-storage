#include "shared_file_storage/client/protocol_client.hpp"

#include <QDateTime>
#include <QStringList>

#include <utility>

namespace shared_file_storage::client::protocol {

namespace {

QString trimmedLine(const QByteArray& line) {
    QString result = QString::fromUtf8(line);
    while (result.endsWith('\n') || result.endsWith('\r')) {
        result.chop(1);
    }
    return result;
}

bool waitForReadyRead(QIODevice& device, const int timeoutMs, QString* errorMessage) {
    if (device.bytesAvailable() > 0) {
        return true;
    }

    if (device.waitForReadyRead(timeoutMs)) {
        return true;
    }

    if (errorMessage != nullptr) {
        *errorMessage = "Timed out while waiting for server response.";
    }
    return false;
}

}  // namespace

QString makeCommand(QString verb, const QStringList& arguments) {
    verb = verb.trimmed().toUpper();
    QStringList tokens;
    tokens.reserve(arguments.size() + 1);
    tokens.push_back(std::move(verb));
    for (const auto& argument : arguments) {
        tokens.push_back(argument);
    }
    return tokens.join(' ') + '\n';
}

ServerReply parseReplyLine(const QByteArray& line) {
    const QString text = trimmedLine(line);
    if (text == "OK") {
        return ServerReply{.ok = true};
    }

    if (text.startsWith("OK ")) {
        return ServerReply{.ok = true, .payload = text.mid(3)};
    }

    if (text.startsWith("ERR ")) {
        const QString rest = text.mid(4);
        const qsizetype space = rest.indexOf(' ');
        if (space < 0) {
            return ServerReply{.ok = false, .code = rest, .message = rest};
        }

        return ServerReply{
            .ok = false,
            .code = rest.left(space),
            .message = rest.mid(space + 1),
        };
    }

    if (text.startsWith("DATA ")) {
        return ServerReply{.ok = true, .code = "DATA", .payload = text.mid(5)};
    }

    return ServerReply{
        .ok = false,
        .code = "protocol_error",
        .message = "Unexpected server reply: " + text,
    };
}

bool isProtocolSafeFileName(const QString& fileName) {
    if (fileName.isEmpty() || fileName == "." || fileName == "..") {
        return false;
    }

    for (const QChar ch : fileName) {
        if (ch.isSpace() || ch == '/' || ch == '\\' || ch == ':' || ch == QChar('\0')) {
            return false;
        }
    }
    return true;
}

QString formatSize(const quint64 bytes) {
    static constexpr double kib = 1024.0;
    static constexpr double mib = kib * 1024.0;
    static constexpr double gib = mib * 1024.0;

    if (bytes >= static_cast<quint64>(gib)) {
        return QString::number(static_cast<double>(bytes) / gib, 'f', 2) + " GiB";
    }
    if (bytes >= static_cast<quint64>(mib)) {
        return QString::number(static_cast<double>(bytes) / mib, 'f', 2) + " MiB";
    }
    if (bytes >= static_cast<quint64>(kib)) {
        return QString::number(static_cast<double>(bytes) / kib, 'f', 2) + " KiB";
    }
    return QString::number(bytes) + " B";
}

bool writeLine(QIODevice& device, const QString& line, QString* errorMessage) {
    const QByteArray payload = line.toUtf8();
    qint64 written = 0;
    while (written < payload.size()) {
        const qint64 chunk = device.write(payload.constData() + written, payload.size() - written);
        if (chunk < 0) {
            if (errorMessage != nullptr) {
                *errorMessage = device.errorString();
            }
            return false;
        }
        written += chunk;
        if (!device.waitForBytesWritten(30000)) {
            if (errorMessage != nullptr) {
                *errorMessage = device.errorString();
            }
            return false;
        }
    }
    return true;
}

bool readLine(QIODevice& device, QByteArray* line, QString* errorMessage, const int timeoutMs) {
    if (line == nullptr) {
        return false;
    }

    while (!device.canReadLine()) {
        if (!waitForReadyRead(device, timeoutMs, errorMessage)) {
            return false;
        }
    }

    *line = device.readLine();
    return true;
}

bool readExact(QIODevice& device, const qsizetype byteCount, QByteArray* data, QString* errorMessage, const int timeoutMs) {
    if (data == nullptr || byteCount < 0) {
        return false;
    }

    data->clear();
    data->reserve(byteCount);
    while (data->size() < byteCount) {
        if (device.bytesAvailable() == 0 && !waitForReadyRead(device, timeoutMs, errorMessage)) {
            return false;
        }

        const qsizetype remaining = byteCount - data->size();
        const QByteArray chunk = device.read(remaining);
        if (chunk.isEmpty() && device.bytesAvailable() == 0) {
            if (errorMessage != nullptr) {
                *errorMessage = "Connection closed while reading binary payload.";
            }
            return false;
        }
        data->append(chunk);
    }
    return true;
}

bool expectOk(QIODevice& device, ServerReply* reply, QString* errorMessage, const int timeoutMs) {
    QByteArray line;
    if (!readLine(device, &line, errorMessage, timeoutMs)) {
        return false;
    }

    const ServerReply parsed = parseReplyLine(line);
    if (reply != nullptr) {
        *reply = parsed;
    }

    if (!parsed.ok) {
        if (errorMessage != nullptr) {
            *errorMessage = parsed.message.isEmpty() ? parsed.code : parsed.message;
        }
        return false;
    }

    return true;
}

bool readFileList(QIODevice& device, RemoteFileList* files, QString* errorMessage, const int timeoutMs) {
    if (files == nullptr) {
        return false;
    }

    ServerReply header;
    if (!expectOk(device, &header, errorMessage, timeoutMs)) {
        return false;
    }

    bool countOk = false;
    const int expectedCount = header.payload.toInt(&countOk);
    if (!countOk || expectedCount < 0) {
        if (errorMessage != nullptr) {
            *errorMessage = "Invalid LIST header from server.";
        }
        return false;
    }

    RemoteFileList result;
    result.reserve(expectedCount);
    for (;;) {
        QByteArray rawLine;
        if (!readLine(device, &rawLine, errorMessage, timeoutMs)) {
            return false;
        }

        const QString line = trimmedLine(rawLine);
        if (line == "END") {
            break;
        }

        const QStringList tokens = line.split(' ', Qt::SkipEmptyParts);
        if (tokens.size() != 4 || tokens[0] != "FILE") {
            if (errorMessage != nullptr) {
                *errorMessage = "Invalid FILE entry from server.";
            }
            return false;
        }

        bool sizeOk = false;
        bool timestampOk = false;
        const quint64 sizeBytes = tokens[2].toULongLong(&sizeOk);
        const qint64 timestampMillis = tokens[3].toLongLong(&timestampOk);
        if (!sizeOk || !timestampOk) {
            if (errorMessage != nullptr) {
                *errorMessage = "Invalid file metadata from server.";
            }
            return false;
        }

        result.push_back(RemoteFile{
            .name = tokens[1],
            .sizeBytes = sizeBytes,
            .lastModifiedAt = QDateTime::fromMSecsSinceEpoch(timestampMillis),
        });
    }

    if (result.size() != expectedCount) {
        if (errorMessage != nullptr) {
            *errorMessage = "LIST item count does not match server header.";
        }
        return false;
    }

    *files = std::move(result);
    return true;
}

}  // namespace shared_file_storage::client::protocol
