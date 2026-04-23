#include "shared_file_storage/client/main_window.hpp"

#include "shared_file_storage/client/protocol_client.hpp"

#include <QDateTime>
#include <QFileInfo>
#include <QFileDialog>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMetaObject>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardItem>
#include <QStyle>
#include <QTableView>
#include <QToolBar>
#include <QVBoxLayout>

namespace shared_file_storage::client {

namespace {

enum Columns {
    NameColumn = 0,
    SizeColumn,
    ModifiedColumn,
};

QStandardItem* readonlyItem(const QString& text) {
    auto* item = new QStandardItem(text);
    item->setEditable(false);
    return item;
}

}  // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent),
      worker_(new NetworkWorker()) {
    buildUi();

    worker_->moveToThread(&workerThread_);
    connect(&workerThread_, &QThread::finished, worker_, &QObject::deleteLater);
    connect(this, &MainWindow::requestConnect, worker_, &NetworkWorker::connectToServer);
    connect(this, &MainWindow::requestDisconnect, worker_, &NetworkWorker::disconnectFromServer);
    connect(this, &MainWindow::requestRefresh, worker_, &NetworkWorker::refreshFiles);
    connect(this, &MainWindow::requestDelete, worker_, &NetworkWorker::deleteFile);
    connect(this, &MainWindow::requestUpload, worker_, &NetworkWorker::uploadFile);
    connect(this, &MainWindow::requestDownload, worker_, &NetworkWorker::downloadFile);

    connect(worker_, &NetworkWorker::connected, this, [this] {
        setConnectedState(true);
        emit requestRefresh();
    });
    connect(worker_, &NetworkWorker::disconnected, this, [this] {
        setConnectedState(false);
    });
    connect(worker_, &NetworkWorker::filesReceived, this, &MainWindow::applyFiles);
    connect(worker_, &NetworkWorker::operationSucceeded, this, &MainWindow::showSuccess);
    connect(worker_, &NetworkWorker::operationFailed, this, &MainWindow::showFailure);
    connect(worker_, &NetworkWorker::transferProgress, this, &MainWindow::updateProgress);

    workerThread_.start();
    setConnectedState(false);
}

MainWindow::~MainWindow() {
    if (workerThread_.isRunning()) {
        QMetaObject::invokeMethod(worker_, "disconnectFromServer", Qt::BlockingQueuedConnection);
    }
    workerThread_.quit();
    workerThread_.wait(2000);
}

void MainWindow::onConnectClicked() {
    if (connected_) {
        emit requestDisconnect();
        return;
    }

    statusLabel_->setText("Connecting...");
    emit requestConnect(hostEdit_->text().trimmed(), static_cast<quint16>(portSpin_->value()));
}

void MainWindow::onUploadClicked() {
    const QString path = QFileDialog::getOpenFileName(this, "Upload file");
    if (path.isEmpty()) {
        return;
    }

    const QFileInfo info(path);
    if (!protocol::isProtocolSafeFileName(info.fileName())) {
        QMessageBox::warning(this, "Upload", "This file name is not supported by the current server protocol.");
        return;
    }

    bool overwrite = false;
    if (modelContainsFile(info.fileName())) {
        const auto answer = QMessageBox::question(
            this,
            "Overwrite",
            "A file with this name already exists on the server. Replace it?"
        );
        if (answer != QMessageBox::Yes) {
            return;
        }
        overwrite = true;
    }

    progressBar_->setValue(0);
    statusLabel_->setText("Uploading " + info.fileName());
    emit requestUpload(path, overwrite);
}

void MainWindow::onDownloadClicked() {
    const QString name = selectedFileName();
    if (name.isEmpty()) {
        return;
    }

    const QString path = QFileDialog::getSaveFileName(this, "Download file", name);
    if (path.isEmpty()) {
        return;
    }

    progressBar_->setValue(0);
    statusLabel_->setText("Downloading " + name);
    emit requestDownload(name, path);
}

void MainWindow::onDeleteClicked() {
    const QString name = selectedFileName();
    if (name.isEmpty()) {
        return;
    }

    const auto answer = QMessageBox::question(this, "Delete", "Delete " + name + "?");
    if (answer != QMessageBox::Yes) {
        return;
    }

    emit requestDelete(name);
}

void MainWindow::applyFiles(const RemoteFileList files) {
    model_.removeRows(0, model_.rowCount());

    for (const auto& file : files) {
        QList<QStandardItem*> row;
        row << readonlyItem(file.name);
        row << readonlyItem(protocol::formatSize(file.sizeBytes));
        row << readonlyItem(file.lastModifiedAt.toLocalTime().toString("yyyy-MM-dd HH:mm:ss"));
        row[NameColumn]->setData(file.name, Qt::UserRole);
        row[SizeColumn]->setData(file.sizeBytes, Qt::UserRole);
        model_.appendRow(row);
    }

    statusLabel_->setText("Files: " + QString::number(files.size()));
}

void MainWindow::showSuccess(const QString& message) {
    statusLabel_->setText(message);
}

void MainWindow::showFailure(const QString& message) {
    statusLabel_->setText(message);
    QMessageBox::warning(this, "Operation failed", message);
}

void MainWindow::updateProgress(const QString& fileName, const quint64 transferredBytes, const quint64 totalBytes) {
    progressBar_->setMaximum(totalBytes == 0 ? 1 : 1000);
    const int value = totalBytes == 0 ? 0 : static_cast<int>((transferredBytes * 1000) / totalBytes);
    progressBar_->setValue(value);
    statusLabel_->setText(fileName + " " + protocol::formatSize(transferredBytes) + " / " + protocol::formatSize(totalBytes));
}

QString MainWindow::selectedFileName() const {
    const QModelIndex current = fileTable_->currentIndex();
    if (!current.isValid()) {
        return {};
    }

    return model_.index(current.row(), NameColumn).data(Qt::UserRole).toString();
}

bool MainWindow::modelContainsFile(const QString& fileName) const {
    for (int row = 0; row < model_.rowCount(); ++row) {
        if (model_.index(row, NameColumn).data(Qt::UserRole).toString() == fileName) {
            return true;
        }
    }
    return false;
}

void MainWindow::setConnectedState(const bool connected) {
    connected_ = connected;
    connectButton_->setText(connected ? "Disconnect" : "Connect");
    refreshButton_->setEnabled(connected);
    uploadButton_->setEnabled(connected);
    downloadButton_->setEnabled(connected);
    deleteButton_->setEnabled(connected);
    hostEdit_->setEnabled(!connected);
    portSpin_->setEnabled(!connected);
    if (!connected) {
        statusLabel_->setText("Disconnected");
        model_.removeRows(0, model_.rowCount());
    }
}

void MainWindow::buildUi() {
    setWindowTitle("Shared File Storage");
    resize(860, 520);

    auto* central = new QWidget(this);
    auto* rootLayout = new QVBoxLayout(central);
    rootLayout->setContentsMargins(10, 10, 10, 10);
    rootLayout->setSpacing(8);

    auto* topLayout = new QHBoxLayout();
    hostEdit_ = new QLineEdit("127.0.0.1", central);
    portSpin_ = new QSpinBox(central);
    portSpin_->setRange(1, 65535);
    portSpin_->setValue(9090);
    connectButton_ = new QPushButton(style()->standardIcon(QStyle::SP_DialogApplyButton), "Connect", central);

    topLayout->addWidget(new QLabel("Host", central));
    topLayout->addWidget(hostEdit_, 1);
    topLayout->addWidget(new QLabel("Port", central));
    topLayout->addWidget(portSpin_);
    topLayout->addWidget(connectButton_);
    rootLayout->addLayout(topLayout);

    auto* toolbar = new QToolBar(central);
    toolbar->setIconSize({18, 18});
    refreshButton_ = new QPushButton(style()->standardIcon(QStyle::SP_BrowserReload), "", central);
    uploadButton_ = new QPushButton(style()->standardIcon(QStyle::SP_ArrowUp), "", central);
    downloadButton_ = new QPushButton(style()->standardIcon(QStyle::SP_ArrowDown), "", central);
    deleteButton_ = new QPushButton(style()->standardIcon(QStyle::SP_TrashIcon), "", central);
    refreshButton_->setToolTip("Refresh");
    uploadButton_->setToolTip("Upload");
    downloadButton_->setToolTip("Download");
    deleteButton_->setToolTip("Delete");
    toolbar->addWidget(refreshButton_);
    toolbar->addWidget(uploadButton_);
    toolbar->addWidget(downloadButton_);
    toolbar->addWidget(deleteButton_);
    rootLayout->addWidget(toolbar);

    model_.setHorizontalHeaderLabels({"Name", "Size", "Modified"});
    fileTable_ = new QTableView(central);
    fileTable_->setModel(&model_);
    fileTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    fileTable_->setSelectionMode(QAbstractItemView::SingleSelection);
    fileTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    fileTable_->horizontalHeader()->setSectionResizeMode(NameColumn, QHeaderView::Stretch);
    fileTable_->horizontalHeader()->setSectionResizeMode(SizeColumn, QHeaderView::ResizeToContents);
    fileTable_->horizontalHeader()->setSectionResizeMode(ModifiedColumn, QHeaderView::ResizeToContents);
    rootLayout->addWidget(fileTable_, 1);

    auto* bottomLayout = new QHBoxLayout();
    progressBar_ = new QProgressBar(central);
    progressBar_->setRange(0, 1000);
    progressBar_->setTextVisible(false);
    statusLabel_ = new QLabel("Disconnected", central);
    bottomLayout->addWidget(progressBar_, 1);
    bottomLayout->addWidget(statusLabel_, 2);
    rootLayout->addLayout(bottomLayout);

    setCentralWidget(central);

    connect(connectButton_, &QPushButton::clicked, this, &MainWindow::onConnectClicked);
    connect(refreshButton_, &QPushButton::clicked, this, [this] {
        emit requestRefresh();
    });
    connect(uploadButton_, &QPushButton::clicked, this, &MainWindow::onUploadClicked);
    connect(downloadButton_, &QPushButton::clicked, this, &MainWindow::onDownloadClicked);
    connect(deleteButton_, &QPushButton::clicked, this, &MainWindow::onDeleteClicked);
}

}  // namespace shared_file_storage::client
