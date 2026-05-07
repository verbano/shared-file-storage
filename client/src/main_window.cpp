#include "shared_file_storage/client/main_window.hpp"

#include "shared_file_storage/client/protocol_client.hpp"

#include <QDateTime>
#include <QFileInfo>
#include <QFileDialog>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QIcon>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMetaObject>
#include <QFrame>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardItem>
#include <QStyle>
#include <QTableView>
#include <QToolBar>
#include <QToolTip>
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

    beginTransferUi("Uploading " + info.fileName());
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

    beginTransferUi("Downloading " + name);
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
    endTransferUi(message);
}

void MainWindow::showFailure(const QString& message) {
    endTransferUi(message);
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

void MainWindow::beginTransferUi(const QString& statusText) {
    progressBar_->setValue(0);
    progressBar_->show();
    statusLabel_->setText(statusText);
}

void MainWindow::endTransferUi(const QString& statusText) {
    progressBar_->setValue(0);
    progressBar_->hide();
    statusLabel_->setText(statusText);
}

void MainWindow::setConnectedState(const bool connected) {
    connected_ = connected;
    connectButton_->setText(connected ? "Disconnect" : "Connect");
    connectButton_->setProperty("connected", connected);
    connectButton_->style()->unpolish(connectButton_);
    connectButton_->style()->polish(connectButton_);
    connectButton_->update();
    refreshButton_->setEnabled(connected);
    uploadButton_->setEnabled(connected);
    downloadButton_->setEnabled(connected);
    deleteButton_->setEnabled(connected);
    hostEdit_->setEnabled(!connected);
    portSpin_->setEnabled(!connected);
    if (!connected) {
        endTransferUi("Disconnected");
        model_.removeRows(0, model_.rowCount());
    }
}

void MainWindow::buildUi() {
    setWindowTitle("Shared File Storage");
    resize(860, 520);
    setStyleSheet(
        "QMainWindow {"
        "  background: #f3f6fb;"
        "}"
        "QWidget {"
        "  color: #1f2937;"
        "  font-size: 13px;"
        "}"
        "QLabel {"
        "  color: #374151;"
        "}"
        "QLineEdit, QSpinBox {"
        "  background: #ffffff;"
        "  border: 1px solid #cbd5e1;"
        "  border-radius: 6px;"
        "  padding: 6px 8px;"
        "  min-height: 18px;"
        "}"
        "QLineEdit:focus, QSpinBox:focus {"
        "  border: 1px solid #2563eb;"
        "}"
        "QPushButton {"
        "  background: #ffffff;"
        "  border: 1px solid #cbd5e1;"
        "  border-radius: 6px;"
        "  padding: 7px 12px;"
        "}"
        "QPushButton:hover {"
        "  background: #eff6ff;"
        "  border-color: #93c5fd;"
        "}"
        "QPushButton:pressed {"
        "  background: #dbeafe;"
        "}"
        "QPushButton:disabled {"
        "  color: #94a3b8;"
        "  background: #f8fafc;"
        "  border-color: #e2e8f0;"
        "}"
        "QPushButton#connectButton {"
        "  background: #2563eb;"
        "  color: white;"
        "  border: 1px solid #1d4ed8;"
        "  font-weight: 600;"
        "}"
        "QPushButton#connectButton:hover {"
        "  background: #1d4ed8;"
        "}"
        "QPushButton#connectButton[connected=\"true\"] {"
        "  background: #ef4444;"
        "  border: 1px solid #dc2626;"
        "}"
        "QPushButton#connectButton[connected=\"true\"]:hover {"
        "  background: #dc2626;"
        "}"
        "QPushButton#toolButton {"
        "  min-width: 38px;"
        "  max-width: 38px;"
        "  min-height: 38px;"
        "  max-height: 38px;"
        "  padding: 0;"
        "}"
        "QToolBar {"
        "  background: #ffffff;"
        "  border: 1px solid #dbe3ef;"
        "  border-radius: 8px;"
        "  spacing: 6px;"
        "  padding: 6px;"
        "}"
        "QTableView {"
        "  background: #ffffff;"
        "  alternate-background-color: #f8fafc;"
        "  border: 1px solid #dbe3ef;"
        "  border-radius: 8px;"
        "  gridline-color: #eef2f7;"
        "  selection-background-color: #dbeafe;"
        "  selection-color: #0f172a;"
        "}"
        "QTableView::item {"
        "  padding: 8px 6px;"
        "}"
        "QTableView::item:hover {"
        "  background: #eff6ff;"
        "}"
        "QHeaderView::section {"
        "  background: #eff4fb;"
        "  color: #475569;"
        "  border: none;"
        "  border-bottom: 1px solid #dbe3ef;"
        "  padding: 8px;"
        "  font-weight: 600;"
        "}"
        "QWidget#statusPanel {"
        "  background: #ffffff;"
        "  border: 1px solid #dbe3ef;"
        "  border-radius: 8px;"
        "}"
        "QLabel#statusLabel {"
        "  color: #475569;"
        "  font-weight: 500;"
        "}"
        "QProgressBar {"
        "  background: #e5e7eb;"
        "  border: none;"
        "  border-radius: 5px;"
        "  min-height: 10px;"
        "  max-height: 10px;"
        "}"
        "QProgressBar::chunk {"
        "  background: #22c55e;"
        "  border-radius: 5px;"
        "}"
    );

    auto* central = new QWidget(this);
    auto* rootLayout = new QVBoxLayout(central);
    rootLayout->setContentsMargins(14, 14, 14, 14);
    rootLayout->setSpacing(10);

    auto* topLayout = new QHBoxLayout();
    topLayout->setSpacing(8);
    hostEdit_ = new QLineEdit("127.0.0.1", central);
    hostEdit_->setPlaceholderText("Server address");
    portSpin_ = new QSpinBox(central);
    portSpin_->setRange(1, 65535);
    portSpin_->setValue(9090);
    connectButton_ = new QPushButton("Connect", central);
    connectButton_->setObjectName("connectButton");

    topLayout->addWidget(new QLabel("Host", central));
    topLayout->addWidget(hostEdit_, 1);
    topLayout->addWidget(new QLabel("Port", central));
    topLayout->addWidget(portSpin_);
    topLayout->addWidget(connectButton_);
    rootLayout->addLayout(topLayout);

    auto* toolbar = new QToolBar(central);
    toolbar->setIconSize({20, 20});
    refreshButton_ = new QPushButton(style()->standardIcon(QStyle::SP_BrowserReload), "", central);
    uploadButton_ = new QPushButton(style()->standardIcon(QStyle::SP_ArrowUp), "", central);
    downloadButton_ = new QPushButton(style()->standardIcon(QStyle::SP_ArrowDown), "", central);
    deleteButton_ = new QPushButton(style()->standardIcon(QStyle::SP_TrashIcon), "", central);
    refreshButton_->setObjectName("toolButton");
    uploadButton_->setObjectName("toolButton");
    downloadButton_->setObjectName("toolButton");
    deleteButton_->setObjectName("toolButton");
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
    fileTable_->setAlternatingRowColors(true);
    fileTable_->setShowGrid(false);
    fileTable_->verticalHeader()->setVisible(false);
    fileTable_->horizontalHeader()->setHighlightSections(false);
    fileTable_->setMouseTracking(true);
    fileTable_->verticalHeader()->setDefaultSectionSize(36);
    fileTable_->horizontalHeader()->setSectionResizeMode(NameColumn, QHeaderView::Stretch);
    fileTable_->horizontalHeader()->setSectionResizeMode(SizeColumn, QHeaderView::ResizeToContents);
    fileTable_->horizontalHeader()->setSectionResizeMode(ModifiedColumn, QHeaderView::ResizeToContents);
    rootLayout->addWidget(fileTable_, 1);

    statusPanel_ = new QFrame(central);
    statusPanel_->setObjectName("statusPanel");
    auto* bottomLayout = new QHBoxLayout(statusPanel_);
    bottomLayout->setContentsMargins(12, 8, 12, 8);
    bottomLayout->setSpacing(10);

    progressBar_ = new QProgressBar(statusPanel_);
    progressBar_->setRange(0, 1000);
    progressBar_->setTextVisible(false);
    progressBar_->hide();
    statusLabel_ = new QLabel("Disconnected", statusPanel_);
    statusLabel_->setObjectName("statusLabel");
    bottomLayout->addWidget(progressBar_, 1);
    bottomLayout->addWidget(statusLabel_, 2);
    rootLayout->addWidget(statusPanel_);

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
