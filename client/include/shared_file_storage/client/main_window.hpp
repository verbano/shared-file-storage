#pragma once

#include "shared_file_storage/client/network_worker.hpp"
#include "shared_file_storage/client/remote_file.hpp"

#include <QMainWindow>
#include <QStandardItemModel>
#include <QThread>

class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTableView;
class QWidget;

namespace shared_file_storage::client {

class MainWindow final : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

signals:
    void requestConnect(QString host, quint16 port);
    void requestDisconnect();
    void requestRefresh();
    void requestDelete(QString fileName);
    void requestUpload(QString localPath, bool overwrite);
    void requestDownload(QString fileName, QString targetPath);

private slots:
    void onConnectClicked();
    void onUploadClicked();
    void onDownloadClicked();
    void onDeleteClicked();
    void applyFiles(RemoteFileList files);
    void showSuccess(const QString& message);
    void showFailure(const QString& message);
    void updateProgress(const QString& fileName, quint64 transferredBytes, quint64 totalBytes);

private:
    [[nodiscard]] QString selectedFileName() const;
    [[nodiscard]] bool modelContainsFile(const QString& fileName) const;
    void beginTransferUi(const QString& statusText);
    void endTransferUi(const QString& statusText);
    void setConnectedState(bool connected);
    void buildUi();

    QThread workerThread_;
    NetworkWorker* worker_{nullptr};

    QLineEdit* hostEdit_{nullptr};
    QSpinBox* portSpin_{nullptr};
    QPushButton* connectButton_{nullptr};
    QPushButton* refreshButton_{nullptr};
    QPushButton* uploadButton_{nullptr};
    QPushButton* downloadButton_{nullptr};
    QPushButton* deleteButton_{nullptr};
    QTableView* fileTable_{nullptr};
    QWidget* statusPanel_{nullptr};
    QProgressBar* progressBar_{nullptr};
    QLabel* statusLabel_{nullptr};
    QStandardItemModel model_;
    bool connected_{false};
};

}  // namespace shared_file_storage::client
