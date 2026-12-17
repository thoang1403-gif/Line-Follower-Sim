#include "source.h"

#include <QRandomGenerator>
#include <algorithm>
#include <cmath>

namespace {

constexpr int kSimPeriodMs = 100;
constexpr qint64 kSerialReadBuffer = 4096;
constexpr qint64 kMaxPendingTxBytes = 256;
constexpr int kSimAckDelayMs = 40;
constexpr int kSimPwmMin = 20;
constexpr int kSimPwmMax = 180;
constexpr int kSimPwmMaxStep = 10;
constexpr int64_t kSimPwmCooldownMs = 3000;
constexpr double kSimDtSec = 0.1;

} // namespace

Source::Source(QObject *parent) : QObject(parent) {
    connect(&timer, &QTimer::timeout, this, [this] { tick(); });
    serial.setReadBufferSize(kSerialReadBuffer);

    connect(&serial, &QSerialPort::readyRead, this, [this] {
        const QByteArray chunk = serial.readAll();
        if (bytes) {
            bytes(chunk.toStdString());
        }
    });

    connect(&serial, &QSerialPort::errorOccurred, this, [this](QSerialPort::SerialPortError err) {
        if (opened && err != QSerialPort::NoError && err != QSerialPort::TimeoutError) {
            const QString reason = serial.errorString();
            close();
            if (disconnected) {
                disconnected(reason);
            }
        }
    });
}

bool Source::open(const QString &port, int baud, QString &error) {
    close();
    simulation = (port == "DEMO");
    if (simulation) {
        s = {};
        s.boot = QRandomGenerator::global()->generate() | 1U;
        s.base = 80;
        s.kp = 30.0;
        s.kd = 2.0;
        s.mode = 0;
        count = 0;
        integral = 0.0;
        prevError = 0.0;
        lastCommand = -100000;
        opened = true;
        timer.start(kSimPeriodMs);
        return true;
    }

    serial.setPortName(port);
    serial.setBaudRate(baud);
    serial.setDataBits(QSerialPort::Data8);
    serial.setParity(QSerialPort::NoParity);
    serial.setStopBits(QSerialPort::OneStop);
    serial.setFlowControl(QSerialPort::NoFlowControl);

    if (!serial.open(QIODevice::ReadWrite)) {
        error = serial.errorString();
        return false;
    }
    opened = true;
    return true;
}

void Source::close() {
    opened = false;
    timer.stop();
    if (serial.isOpen()) {
        serial.close();
    }
}

void Source::demoGains(double kp, double ki, double kd) {
    if (!simulation) {
        return;
    }
    s.kp = kp;
    s.ki = ki;
    s.kd = kd;
    integral = 0.0;
    prevError = 0.0;
}

bool Source::writeSerialFrame(const std::string &frame) {
    if (serial.bytesToWrite() > kMaxPendingTxBytes) {
        return false;
    }
    const QByteArray data = QByteArray::fromStdString(frame);
    return serial.write(data) == data.size();
}

void Source::scheduleSimulatedAck(uint32_t id, int code, const char *op) {
    const std::string wire = lf::frame(
        "A,1," + std::to_string(id) + "," + std::to_string(code) + "," +
        std::to_string(s.base) + "," + op);
    QTimer::singleShot(kSimAckDelayMs, this, [this, wire] {
        if (opened && bytes && !paused) {
            bytes(wire);
        }
    });
}

void Source::ping() {
    if (opened && !simulation && serial.bytesToWrite() < kMaxPendingTxBytes) {
        serial.write(QByteArray::fromStdString(lf::command(0, "PING", 0)));
    }
}

bool Source::sendPWM(uint32_t id, int target) {
    if (!opened) {
        return false;
    }
    if (!simulation) {
        return writeSerialFrame(lf::command(id, "PWM", target));
    }

    int code = 0;
    if (target < kSimPwmMin || target > kSimPwmMax || std::abs(target - s.base) > kSimPwmMaxStep) {
        code = 1;
    } else if (s.mode != 1) {
        code = 2;
    } else if (static_cast<int64_t>(s.tick) - lastCommand < kSimPwmCooldownMs) {
        code = 3;
    }

    if (code == 0) {
        s.base = target;
        lastCommand = s.tick;
    }
    scheduleSimulatedAck(id, code, "PWM");
    return true;
}

bool Source::sendPID(uint32_t id, double kp, double ki, double kd) {
    if (!opened) {
        return false;
    }
    if (!simulation) {
        return writeSerialFrame(lf::commandPID(id, kp, ki, kd));
    }

    const int code = (kp < 0.0 || kp > 200.0 || ki < 0.0 || ki > 50.0 || kd < 0.0 || kd > 100.0) ? 1 : 0;
    if (code == 0) {
        demoGains(kp, ki, kd);
    }
    scheduleSimulatedAck(id, code, "PID");
    return true;
}

void Source::updateSimulatedSensors(int kind) {
    if (!automatic) {
        s.left = manualLeft;
        s.right = manualRight;
        return;
    }

    static const int oscPattern[16] = {0, 1, 1, 1, 1, 0, -1, -1, -1, 0, 1, 1, -1, -1, -1, -1};
    int e = 0;
    if (kind == 0) {
        e = (count % 30 < 3) ? 1 : 0;
    } else if (kind == 1) {
        e = oscPattern[count % 16];
    } else if (kind == 2) {
        e = (count % 80 < 50) ? 1 : -1;
    } else if (kind == 3) {
        e = ((count / 12) % 2) ? 1 : -1;
    }

    s.left = (e < 0) ? 1 : 0;
    s.right = (e > 0) ? 1 : 0;
}

void Source::stepSimulatedPid() {
    s.error = s.right - s.left;
    const double derivative = (s.error - prevError) / kSimDtSec;
    const double candidate = integral + s.error * kSimDtSec;
    const double tentative = s.kp * s.error + s.ki * candidate + s.kd * derivative;

    if (std::abs(tentative) <= 255.0 ||
        (tentative > 255.0 && s.error < 0.0) ||
        (tentative < -255.0 && s.error > 0.0)) {
        integral = candidate;
    }
    if (s.ki == 0.0) {
        integral = 0.0;
    }

    s.output = s.mode ? std::clamp(s.kp * s.error + s.ki * integral + s.kd * derivative, -255.0, 255.0) : 0.0;
    prevError = s.error;
    s.pwmL = s.mode ? std::clamp(static_cast<int>(std::lround(s.base + s.output)), 0, 255) : 0;
    s.pwmR = s.mode ? std::clamp(static_cast<int>(std::lround(s.base - s.output)), 0, 255) : 0;
}

void Source::tick() {
    s.tick += kSimPeriodMs;
    ++count;
    if (paused) {
        return;
    }

    const int kind = (scenario == 4) ? ((count / 80) % 4) : scenario;
    if (s.mode != 0) {
        const int mode = (kind == 2 && (count % 80) >= 55) ? 2 : 1;
        if (mode == 2 && s.mode != 2) {
            ++s.losses;
            s.lastLoss = s.tick;
        }
        s.mode = mode;
    }

    updateSimulatedSensors(kind);
    stepSimulatedPid();
    ++s.seq;

    const std::string wire = lf::encode(s);
    // Dùng cùng luồng giải mã như HC-05, kể cả trường hợp gói tin bị tách làm hai.
    if (bytes) {
        const size_t middle = wire.size() / 2;
        bytes(wire.substr(0, middle));
        bytes(wire.substr(middle));
    }
}
