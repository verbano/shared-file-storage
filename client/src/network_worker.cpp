#include "shared_file_storage/client/network_worker.hpp"

#include "shared_file_storage/client/protocol_client.hpp"

#include <QFile>
#include <QFileInfo>

#include <algorithm>

namespace shared_file_storage::client {

NetworkWorker::NetworkWorker(QObject* parent)
    : QObject(parent) {
    qRegisterMetaType<RemoteFileList>("shared_file_storage::client::RemoteFileList");
}

NetworkWorker::~NetworkWorker() {
    if (socket_ != nullptr) {
        socket_->disconnectFromHost();
    }
}

void NetworkWorker::connectToServer(const QString& host, const quint16 port) {
    auto& tcpSocket = socket();
    if (tcpSocket.state() != QAbstractSocket::UnconnectedState) {
        tcpSocket.disconnectFromHost();
        tcpSocket.waitForDisconnected(1000);
    }

    tcpSocket.connectToHost(host, port);
    if (!tcpSocket.waitForConnected(kTimeoutMs)) {
        fail("Connection failed: " + tcpSocket.errorString());
        return;
    }

    connected_ = true;
    emit connected();
    emit operationSucceeded("Connected to " + host + ":" + QString::number(port));
}

void NetworkWorker::disconnectFromServer() {
    auto& tcpSocket = socket();
    if (tcpSocket.state() == QAbstractSocket::UnconnectedState) {
        emitDisconnectedIfNeeded();
        return;
    }

    QString ignored;
    sendCommandExpectOk(protocol::makeCommand("QUIT"), &ignored);
    tcpSocket.disconnectFromHost();
    tcpSocket.waitForDisconnected(1000);
    emitDisconnectedIfNeeded();
}

void NetworkWorker::refreshFiles() {
    if (!ensureConnected()) {
        return;
    }

    QString error;
    if (!protocol::writeLine(socket(), protocol::makeCommand("LIST"), &error)) {
        fail(error);
        return;
    }

    RemoteFileList files;
    if (!protocol::readFileList(socket(), &files, &error, kTimeoutMs)) {
        fail(error);
        return;
    }

    emit filesReceived(files);
}

void NetworkWorker::deleteFile(const QString& fileName) {
    if (!ensureConnected() || !protocol::isProtocolSafeFileName(fileName)) {
        fail("Invalid file name.");
        return;
    }

    if (!sendCommandExpectOk(protocol::makeCommand("DELETE", {fileName}))) {
        return;
    }

    emit operationSucceeded("Deleted " + fileName);
    refreshFiles();
}

void NetworkWorker::uploadFile(const QString& localPath, const bool overwrite) {
    if (!ensureConnected()) {
        return;
    }

    QFileInfo info(localPath);
    const QString fileName = info.fileName();
    if (!info.isFile() || !info.isReadable()) {
        fail("Selected path is not a readable file.");
        return;
    }
    if (!protocol::isProtocolSafeFileName(fileName)) {
        fail("File name is not supported by the current protocol.");
        return;
    }

    QFile file(localPath);
    if (!file.open(QIODevice::ReadOnly)) {
        fail("Cannot open local file: " + file.errorString());
        return;
    }

    const quint64 totalSize = static_cast<quint64>(file.size());
    const QString mode = overwrite ? "replace" : "reject";
    const QStringList uploadArgs{fileName, QString::number(totalSize), mode};
    QString payload;

    QString error;
    if (!protocol::writeLine(socket(), protocol::makeCommand("UPLOAD_RESUME", uploadArgs), &error)) {
        fail(error);
        return;
    }

    QByteArray resumeLine;
    if (!protocol::readLine(socket(), &resumeLine, &error, kTimeoutMs)) {
        fail(error);
        return;
    }

    const auto resumeReply = protocol::parseReplyLine(resumeLine);
    if (resumeReply.ok) {
        payload = resumeReply.payload;
    } else if (resumeReply.code == "file_not_found") {
        if (!sendCommandExpectOk(protocol::makeCommand("UPLOAD_BEGIN", uploadArgs), &payload)) {
            return;
        }
    } else {
        fail(resumeReply.message.isEmpty() ? resumeReply.code : resumeReply.message);
        return;
    }

    bool offsetOk = false;
    quint64 committed = payload.toULongLong(&offsetOk);
    if (!offsetOk || committed > totalSize) {
        fail("Server returned invalid upload offset.");
        return;
    }
    if (!file.seek(static_cast<qint64>(committed))) {
        fail("Cannot seek local file for upload.");
        return;
    }

    emit transferProgress(fileName, committed, totalSize);
    while (!file.atEnd()) {
        const QByteArray chunk = file.read(kChunkSize);
        if (chunk.isEmpty() && file.error() != QFile::NoError) {
            fail("Cannot read local file: " + file.errorString());
            return;
        }

        QString error;
        if (!protocol::writeLine(socket(), protocol::makeCommand("UPLOAD_CHUNK", {QString::number(chunk.size())}), &error)) {
            fail(error);
            return;
        }

        protocol::ServerReply ready;
        if (!protocol::expectOk(socket(), &ready, &error, kTimeoutMs) || ready.payload != "READY") {
            fail(error.isEmpty() ? "Server did not accept upload chunk." : error);
            return;
        }

        if (socket().write(chunk) != chunk.size() || !socket().waitForBytesWritten(kTimeoutMs)) {
            fail("Failed to send upload chunk: " + socket().errorString());
            return;
        }

        protocol::ServerReply chunkReply;
        if (!protocol::expectOk(socket(), &chunkReply, &error, kTimeoutMs)) {
            fail(error);
            return;
        }

        bool committedOk = false;
        committed = chunkReply.payload.toULongLong(&committedOk);
        if (!committedOk) {
            fail("Server returned invalid committed byte count.");
            return;
        }
        emit transferProgress(fileName, committed, totalSize);
    }

    QString commitPayload;
    if (!sendCommandExpectOk(protocol::makeCommand("UPLOAD_COMMIT"), &commitPayload)) {
        return;
    }

    emit operationSucceeded("Uploaded " + fileName);
    refreshFiles();
}

void NetworkWorker::downloadFile(const QString& fileName, const QString& targetPath) {
    if (!ensureConnected() || !protocol::isProtocolSafeFileName(fileName)) {
        fail("Invalid file name.");
        return;
    }

    QFile output(targetPath);
    quint64 offset = 0;
    if (output.exists()) {
        offset = static_cast<quint64>(QFileInfo(output).size());
    }

    if (!output.open(QIODevice::WriteOnly | QIODevice::Append)) {
        fail("Cannot open destination file: " + output.errorString());
        return;
    }

    QString payload;
    if (!sendCommandExpectOk(protocol::makeCommand("DOWNLOAD_BEGIN", {fileName, QString::number(offset)}), &payload)) {
        return;
    }

    const QStringList beginTokens = payload.split(' ', Qt::SkipEmptyParts);
    if (beginTokens.size() != 2) {
        fail("Server returned invalid download session.");
        return;
    }

    bool totalOk = false;
    bool nextOk = false;
    const quint64 totalSize = beginTokens[0].toULongLong(&totalOk);
    quint64 transferred = beginTokens[1].toULongLong(&nextOk);
    if (!totalOk || !nextOk || transferred != offset) {
        fail("Server returned invalid download offset.");
        return;
    }

    emit transferProgress(fileName, transferred, totalSize);
    while (transferred < totalSize) {
        const quint64 remaining = totalSize - transferred;
        const qsizetype requestSize = static_cast<qsizetype>(std::min<quint64>(remaining, kChunkSize));

        QString error;
        if (!protocol::writeLine(socket(), protocol::makeCommand("DOWNLOAD_CHUNK", {QString::number(requestSize)}), &error)) {
            fail(error);
            return;
        }

        QByteArray header;
        if (!protocol::readLine(socket(), &header, &error, kTimeoutMs)) {
            fail(error);
            return;
        }

        const auto dataReply = protocol::parseReplyLine(header);
        bool chunkSizeOk = false;
        const qsizetype chunkSize = dataReply.payload.toLongLong(&chunkSizeOk);
        if (!dataReply.ok || dataReply.code != "DATA" || !chunkSizeOk || chunkSize < 0) {
            fail("Server returned invalid DATA header.");
            return;
        }

        QByteArray chunk;
        if (!protocol::readExact(socket(), chunkSize, &chunk, &error, kTimeoutMs)) {
            fail(error);
            return;
        }

        if (output.write(chunk) != chunk.size()) {
            fail("Cannot write destination file: " + output.errorString());
            return;
        }
        output.flush();

        transferred += static_cast<quint64>(chunk.size());
        emit transferProgress(fileName, transferred, totalSize);
        if (chunk.isEmpty() && transferred < totalSize) {
            fail("Server ended download before the file was complete.");
            return;
        }
    }

    output.close();
    if (!sendCommandExpectOk(protocol::makeCommand("DOWNLOAD_END"))) {
        return;
    }

    emit operationSucceeded("Downloaded " + fileName);
}

bool NetworkWorker::ensureConnected() {
    if (socket_ != nullptr && socket_->state() == QAbstractSocket::ConnectedState) {
        return true;
    }

    emitDisconnectedIfNeeded();
    fail("Not connected to server.");
    return false;
}

QTcpSocket& NetworkWorker::socket() {
    if (socket_ == nullptr) {
        socket_ = std::make_unique<QTcpSocket>();
        connect(socket_.get(), &QAbstractSocket::disconnected, this, [this] {
            emitDisconnectedIfNeeded();
        });
        connect(socket_.get(), &QAbstractSocket::errorOccurred, this, &NetworkWorker::handleSocketError);
    }
    return *socket_;
}

void NetworkWorker::emitDisconnectedIfNeeded() {
    if (!connected_) {
        return;
    }

    connected_ = false;
    emit disconnected();
}

void NetworkWorker::handleSocketError(const QAbstractSocket::SocketError error) {
    if (error == QAbstractSocket::RemoteHostClosedError || error == QAbstractSocket::NetworkError ||
        error == QAbstractSocket::HostNotFoundError || error == QAbstractSocket::ConnectionRefusedError ||
        error == QAbstractSocket::SocketTimeoutError) {
        emitDisconnectedIfNeeded();
    }
}

bool NetworkWorker::sendCommandExpectOk(const QString& command, QString* payload) {
    QString error;
    if (!protocol::writeLine(socket(), command, &error)) {
        fail(error);
        return false;
    }

    protocol::ServerReply reply;
    if (!protocol::expectOk(socket(), &reply, &error, kTimeoutMs)) {
        fail(error);
        return false;
    }

    if (payload != nullptr) {
        *payload = reply.payload;
    }
    return true;
}

void NetworkWorker::fail(const QString& message) {
    if (socket_ != nullptr && socket_->state() != QAbstractSocket::ConnectedState) {
        emitDisconnectedIfNeeded();
    }
    emit operationFailed(message);
}

}  // namespace shared_file_storage::client
