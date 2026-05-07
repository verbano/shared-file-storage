#pragma once

#include "shared_file_storage/client/remote_file.hpp"

#include <QObject>
#include <QTcpSocket>

#include <memory>

namespace shared_file_storage::client {

class NetworkWorker final : public QObject {
    Q_OBJECT

public:
    explicit NetworkWorker(QObject* parent = nullptr);
    ~NetworkWorker() override;

public slots:
    void connectToServer(const QString& host, quint16 port);
    void disconnectFromServer();
    void refreshFiles();
    void deleteFile(const QString& fileName);
    void uploadFile(const QString& localPath, bool overwrite);
    void downloadFile(const QString& fileName, const QString& targetPath);

signals:
    void connected();
    void disconnected();
    void filesReceived(shared_file_storage::client::RemoteFileList files);
    void operationSucceeded(QString message);
    void operationFailed(QString message);
    void transferProgress(QString fileName, quint64 transferredBytes, quint64 totalBytes);

private:
    static constexpr qsizetype kChunkSize = 64 * 1024;
    static constexpr int kTimeoutMs = 30000;

    [[nodiscard]] bool ensureConnected();
    [[nodiscard]] QTcpSocket& socket();
    void emitDisconnectedIfNeeded();
    void handleSocketError(QAbstractSocket::SocketError error);
    [[nodiscard]] bool sendCommandExpectOk(const QString& command, QString* payload = nullptr);
    void fail(const QString& message);

    std::unique_ptr<QTcpSocket> socket_;
    bool connected_{false};
};

}  // namespace shared_file_storage::client
