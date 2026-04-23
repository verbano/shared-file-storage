#pragma once

#include <QDateTime>
#include <QMetaType>
#include <QString>
#include <QVector>

namespace shared_file_storage::client {

struct RemoteFile {
    QString name;
    quint64 sizeBytes{0};
    QDateTime lastModifiedAt;
};

using RemoteFileList = QVector<RemoteFile>;

}  // namespace shared_file_storage::client

Q_DECLARE_METATYPE(shared_file_storage::client::RemoteFile)
Q_DECLARE_METATYPE(shared_file_storage::client::RemoteFileList)
