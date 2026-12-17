#pragma once

#include <QObject>
#include <QStringList>
#include <QThread>
#include <atomic>
#include <functional>

// Mọi thao tác ghi đĩa chạy tuần tự trên một luồng riêng với hàng đợi giới hạn.
class Journal : public QObject {
    QThread thread;
    QObject *worker = nullptr;
    std::atomic<int> queued{0};
    std::atomic<bool> failed{false};

public:
    std::function<void(QString)> onError;

    explicit Journal(QObject *parent = nullptr);
    ~Journal() override;

    void write(const QString &path, const QByteArray &data, bool append = true);
    bool ok() const { return !failed; }
    void flush();
};

QString csv(const QStringList &fields);
