#include "shared_file_storage/client/protocol_client.hpp"
#include "shared_file_storage/client/network_worker.hpp"

#include <QBuffer>
#include <QSignalSpy>
#include <QTest>

using namespace shared_file_storage::client;

class ClientProtocolTest final : public QObject {
    Q_OBJECT

private slots:
    void makeCommandBuildsTextLine();
    void parseOkReply();
    void parseErrorReply();
    void rejectUnsafeFileNames();
    void formatSizeProducesHumanReadableValues();
    void expectOkAcceptsPayload();
    void expectOkRejectsErrorReply();
    void readExactReadsRequestedBytes();
    void readExactFailsOnShortPayload();
    void readFileListParsesMetadata();
    void readFileListRejectsInvalidHeader();
    void readFileListRejectsInvalidMetadata();
    void readFileListRejectsMismatchedCount();
    void workerReportsErrorWhenDisconnected();
    void workerRejectsUploadWhenDisconnected();
    void workerRejectsDownloadWhenDisconnected();
    void workerRejectsDeleteWhenDisconnected();
};

void ClientProtocolTest::makeCommandBuildsTextLine() {
    QCOMPARE(protocol::makeCommand("upload_begin", {"alpha.txt", "12", "reject"}), QString("UPLOAD_BEGIN alpha.txt 12 reject\n"));
}

void ClientProtocolTest::parseOkReply() {
    const auto reply = protocol::parseReplyLine("OK 42 0\n");
    QVERIFY(reply.ok);
    QCOMPARE(reply.payload, QString("42 0"));
}

void ClientProtocolTest::parseErrorReply() {
    const auto reply = protocol::parseReplyLine("ERR file_busy File is busy\n");
    QVERIFY(!reply.ok);
    QCOMPARE(reply.code, QString("file_busy"));
    QCOMPARE(reply.message, QString("File is busy"));
}

void ClientProtocolTest::rejectUnsafeFileNames() {
    QVERIFY(protocol::isProtocolSafeFileName("report.txt"));
    QVERIFY(!protocol::isProtocolSafeFileName("bad name.txt"));
    QVERIFY(!protocol::isProtocolSafeFileName("../bad.txt"));
    QVERIFY(!protocol::isProtocolSafeFileName("folder/file.txt"));
}

void ClientProtocolTest::formatSizeProducesHumanReadableValues() {
    QCOMPARE(protocol::formatSize(0), QString("0 B"));
    QCOMPARE(protocol::formatSize(1023), QString("1023 B"));
    QCOMPARE(protocol::formatSize(1024), QString("1.00 KiB"));
    QCOMPARE(protocol::formatSize(1024 * 1024), QString("1.00 MiB"));
}

void ClientProtocolTest::expectOkAcceptsPayload() {
    QByteArray payload("OK 10 2\n");
    QBuffer buffer(&payload);
    QVERIFY(buffer.open(QIODevice::ReadOnly));

    protocol::ServerReply reply;
    QString error;
    QVERIFY2(protocol::expectOk(buffer, &reply, &error, 10), qPrintable(error));
    QVERIFY(reply.ok);
    QCOMPARE(reply.payload, QString("10 2"));
}

void ClientProtocolTest::expectOkRejectsErrorReply() {
    QByteArray payload("ERR file_busy File is busy\n");
    QBuffer buffer(&payload);
    QVERIFY(buffer.open(QIODevice::ReadOnly));

    protocol::ServerReply reply;
    QString error;
    QVERIFY(!protocol::expectOk(buffer, &reply, &error, 10));
    QCOMPARE(reply.code, QString("file_busy"));
    QCOMPARE(error, QString("File is busy"));
}

void ClientProtocolTest::readExactReadsRequestedBytes() {
    QByteArray payload("abcdef");
    QBuffer buffer(&payload);
    QVERIFY(buffer.open(QIODevice::ReadOnly));

    QByteArray data;
    QString error;
    QVERIFY2(protocol::readExact(buffer, 4, &data, &error, 10), qPrintable(error));
    QCOMPARE(data, QByteArray("abcd"));
}

void ClientProtocolTest::readExactFailsOnShortPayload() {
    QByteArray payload("abc");
    QBuffer buffer(&payload);
    QVERIFY(buffer.open(QIODevice::ReadOnly));

    QByteArray data;
    QString error;
    QVERIFY(!protocol::readExact(buffer, 4, &data, &error, 10));
    QVERIFY(!error.isEmpty());
}

void ClientProtocolTest::readFileListParsesMetadata() {
    QByteArray payload;
    payload += "OK 2\n";
    payload += "FILE alpha.txt 5 1700000000000\n";
    payload += "FILE beta.bin 8 1700000001000\n";
    payload += "END\n";

    QBuffer buffer(&payload);
    QVERIFY(buffer.open(QIODevice::ReadOnly));

    RemoteFileList files;
    QString error;
    QVERIFY2(protocol::readFileList(buffer, &files, &error, 10), qPrintable(error));
    QCOMPARE(files.size(), 2);
    QCOMPARE(files[0].name, QString("alpha.txt"));
    QCOMPARE(files[0].sizeBytes, quint64{5});
    QCOMPARE(files[1].name, QString("beta.bin"));
    QCOMPARE(files[1].lastModifiedAt.toMSecsSinceEpoch(), qint64{1700000001000});
}

void ClientProtocolTest::readFileListRejectsInvalidHeader() {
    QByteArray payload;
    payload += "OK nope\n";
    payload += "END\n";

    QBuffer buffer(&payload);
    QVERIFY(buffer.open(QIODevice::ReadOnly));

    RemoteFileList files;
    QString error;
    QVERIFY(!protocol::readFileList(buffer, &files, &error, 10));
    QCOMPARE(error, QString("Invalid LIST header from server."));
}

void ClientProtocolTest::readFileListRejectsInvalidMetadata() {
    QByteArray payload;
    payload += "OK 1\n";
    payload += "FILE alpha.txt size bad_timestamp\n";
    payload += "END\n";

    QBuffer buffer(&payload);
    QVERIFY(buffer.open(QIODevice::ReadOnly));

    RemoteFileList files;
    QString error;
    QVERIFY(!protocol::readFileList(buffer, &files, &error, 10));
    QCOMPARE(error, QString("Invalid file metadata from server."));
}

void ClientProtocolTest::readFileListRejectsMismatchedCount() {
    QByteArray payload;
    payload += "OK 2\n";
    payload += "FILE alpha.txt 5 1700000000000\n";
    payload += "END\n";

    QBuffer buffer(&payload);
    QVERIFY(buffer.open(QIODevice::ReadOnly));

    RemoteFileList files;
    QString error;
    QVERIFY(!protocol::readFileList(buffer, &files, &error, 10));
    QCOMPARE(error, QString("LIST item count does not match server header."));
}

void ClientProtocolTest::workerReportsErrorWhenDisconnected() {
    NetworkWorker worker;
    QSignalSpy failures(&worker, &NetworkWorker::operationFailed);

    worker.refreshFiles();

    QCOMPARE(failures.count(), 1);
    QCOMPARE(failures.takeFirst().at(0).toString(), QString("Not connected to server."));
}

void ClientProtocolTest::workerRejectsUploadWhenDisconnected() {
    NetworkWorker worker;
    QSignalSpy failures(&worker, &NetworkWorker::operationFailed);

    worker.uploadFile("C:/tmp/example.bin", false);

    QVERIFY(failures.count() >= 1);
    QCOMPARE(failures.at(0).at(0).toString(), QString("Not connected to server."));
}

void ClientProtocolTest::workerRejectsDownloadWhenDisconnected() {
    NetworkWorker worker;
    QSignalSpy failures(&worker, &NetworkWorker::operationFailed);

    worker.downloadFile("alpha.txt", "C:/tmp/alpha.txt");

    QVERIFY(failures.count() >= 1);
    QCOMPARE(failures.at(0).at(0).toString(), QString("Not connected to server."));
}

void ClientProtocolTest::workerRejectsDeleteWhenDisconnected() {
    NetworkWorker worker;
    QSignalSpy failures(&worker, &NetworkWorker::operationFailed);

    worker.deleteFile("alpha.txt");

    QVERIFY(failures.count() >= 1);
    QCOMPARE(failures.at(0).at(0).toString(), QString("Not connected to server."));
}

QTEST_MAIN(ClientProtocolTest)

#include "client_protocol_tests.moc"
