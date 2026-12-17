#include "journal.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QSaveFile>

namespace {

constexpr int kMaxQueuedWrites = 2000;

bool writeFileOnDisk(const QString &path, const QByteArray &data, bool append) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        return false;
    }
    if (append) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly | QIODevice::Append) &&
               file.write(data) == data.size() &&
               file.flush();
    }
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) &&
           file.write(data) == data.size() &&
           file.commit();
}

} // namespace

Journal::Journal(QObject *parent) : QObject(parent), worker(new QObject) {
    worker->moveToThread(&thread);
    connect(&thread, &QThread::finished, worker, &QObject::deleteLater);
    thread.start();
}

Journal::~Journal() {
    flush();
    thread.quit();
    thread.wait();
}

void Journal::flush() {
    if (thread.isRunning()) {
        QMetaObject::invokeMethod(worker, [] {}, Qt::BlockingQueuedConnection);
    }
}

void Journal::write(const QString &path, const QByteArray &data, bool append) {
    if (failed) {
        return;
    }
    if (++queued > kMaxQueuedWrites) {
        --queued;
        failed = true;
        if (onError) {
            onError("Hàng đợi log đầy; lượt chạy không đủ dữ liệu");
        }
        return;
    }

    QMetaObject::invokeMethod(worker, [this, path, data, append] {
        const bool success = writeFileOnDisk(path, data, append);
        --queued;
        if (!success && !failed.exchange(true)) {
            QMetaObject::invokeMethod(this, [this, path] {
                if (onError) {
                    onError("Không ghi được log: " + path);
                }
            }, Qt::QueuedConnection);
        }
    }, Qt::QueuedConnection);
}

QString csv(const QStringList &fields) {
    QStringList out;
    out.reserve(fields.size());
    for (QString field : fields) {
        field.replace('"', "\"\"");
        out << '"' + field + '"';
    }
    return out.join(',') + '\n';
}
