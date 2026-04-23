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
    void readFileListParsesMetadata();
    void workerReportsErrorWhenDisconnected();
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

void ClientProtocolTest::workerReportsErrorWhenDisconnected() {
    NetworkWorker worker;
    QSignalSpy failures(&worker, &NetworkWorker::operationFailed);

    worker.refreshFiles();

    QCOMPARE(failures.count(), 1);
    QCOMPARE(failures.takeFirst().at(0).toString(), QString("Not connected to server."));
}

QTEST_MAIN(ClientProtocolTest)

#include "client_protocol_tests.moc"
