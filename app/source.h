#pragma once

#include "core/engine.h"
#include <QObject>
#include <QSerialPort>
#include <QTimer>
#include <functional>
#include <string>

class Source : public QObject {
    QSerialPort serial;
    QTimer timer;
    bool opened = false;
    bool simulation = true;
    lf::Sample s;
    int count = 0;
    double integral = 0.0;
    double prevError = 0.0;
    int64_t lastCommand = -100000;

public:
    std::function<void(std::string)> bytes;
    std::function<void(QString)> disconnected;
    bool paused = false;
    bool automatic = true;
    int manualLeft = 0;
    int manualRight = 0;
    int scenario = 0; // 0: ổn định, 1: dao động, 2: nguy cơ, 3: chữ S, 4: chuỗi

    explicit Source(QObject *parent = nullptr);

    bool open(const QString &port, int baud, QString &error);
    void close();
    bool isSimulation() const { return simulation; }
    bool isOpen() const { return opened; }

    bool sendPWM(uint32_t id, int target);
    bool sendPID(uint32_t id, double kp, double ki, double kd);
    void ping();

    void demoGains(double kp, double ki, double kd);
    void demoBase(int base) {
        if (simulation) {
            s.base = base;
        }
    }
    void demoRun(bool running) {
        if (simulation) {
            s.mode = running ? 1 : 0;
        }
    }

private:
    bool writeSerialFrame(const std::string &frame);
    void scheduleSimulatedAck(uint32_t id, int code, const char *op);
    void updateSimulatedSensors(int kind);
    void stepSimulatedPid();
    void tick();
};
