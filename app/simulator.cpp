#include "simulator.h"

#include "controller.h"
#include "error_plot.h"

#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSerialPortInfo>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <utility>

namespace {

constexpr const char *kLightStyleSheet = R"(
    QWidget { color:#0F2942; font-family:'Noto Sans','Segoe UI',sans-serif; font-size:13px; }
    QWidget#simulator { background:#F3F7FC; }
    QFrame#topBar { background:#F8FAFD; border-bottom:1px solid #DCE5F0; }
    QFrame#card { background:#FFFFFF; border:1px solid #CFD9E6; border-radius:8px; }
    QFrame#divider { background:#E2E8F0; border:0; }
    QLabel[role="title"] { font-size:16px; font-weight:700; }
    QLabel[role="section"] { font-size:12px; font-weight:700; }
    QLabel[role="label"] { font-size:12px; color:#475569; }
    QLabel[role="muted"] { font-size:11px; color:#64748B; }
    QLabel[role="bold"] { font-weight:700; }
    QLabel[role="accent"] { font-weight:700; color:#1D63DC; }
    QLabel[box="true"] { background:#F8FAFC; border:1px solid #CBD5E1; border-radius:5px; font-size:14px; font-weight:700; }
    QLabel#aiNote { background:#EBF4FF; border:1px solid #CFE2FA; border-radius:6px; padding:8px; font-size:12px; color:#1E3A5F; }
    QComboBox, QDoubleSpinBox { background:#FFFFFF; border:1px solid #CBD5E1; border-radius:5px; padding:4px 8px; min-height:22px; font-weight:600; }
    QComboBox:disabled, QDoubleSpinBox:disabled { background:#F1F5F9; color:#94A3B8; }
    QPushButton { background:#FFFFFF; border:1px solid #CBD5E1; border-radius:5px; padding:5px 12px; font-weight:600; }
    QPushButton:disabled { background:#F8FAFC; color:#94A3B8; border-color:#E2E8F0; }
    QPushButton#runBtn { background:#1D63DC; border-color:#1D63DC; color:#FFFFFF; font-weight:700; padding:5px 16px; }
    QPushButton#runBtn:disabled { background:#93B4EB; border-color:#93B4EB; }
    QPushButton#stopBtn { background:#C81E1E; border-color:#C81E1E; color:#FFFFFF; font-weight:700; padding:5px 14px; }
    QPushButton#stopBtn:disabled { background:#E5A3A3; border-color:#E5A3A3; }
    QPushButton#pidBtn { background:#0F2942; border-color:#0F2942; color:#FFFFFF; font-weight:700; min-height:22px; }
    QPushButton#pidBtn:disabled { background:#94A3B8; border-color:#94A3B8; }
    QPushButton#aiApplyBtn { background:#F5F9FF; border-color:#2563EB; color:#1D63DC; font-weight:700; min-height:22px; }
    QPushButton#aiApplyBtn:disabled { background:#F8FAFC; border-color:#CBD5E1; color:#94A3B8; }
)";

QLabel *makeLabel(const QString &text, const char *role = "body") {
    auto *label = new QLabel(text);
    label->setProperty("role", role);
    return label;
}

QLabel *makeValueBox() {
    auto *box = new QLabel("—");
    box->setProperty("box", true);
    box->setAlignment(Qt::AlignCenter);
    box->setFixedSize(88, 32);
    return box;
}

QFrame *makeLine() {
    auto *line = new QFrame;
    line->setObjectName("divider");
    line->setFixedHeight(1);
    return line;
}

QString stateName(lf::State s) {
    if (s == lf::State::Stable) return "Ổn định";
    if (s == lf::State::Oscillating) return "Dao động";
    if (s == lf::State::Risk) return "Nguy cơ mất line";
    return "Đang thu thập";
}

} // namespace

class Simulator : public QWidget {
    Controller control;

    // Thanh điều khiển trên cùng
    QLabel *statusDot = nullptr;
    QLabel *statusText = nullptr;
    QComboBox *portBox = nullptr;
    QComboBox *baudBox = nullptr;
    QPushButton *connectBtn = nullptr;
    QLabel *timeLabel = nullptr;
    QPushButton *runBtn = nullptr;
    QPushButton *stopBtn = nullptr;

    // Khối thông tin bên trái
    QLabel *leftSensor = nullptr;
    QLabel *rightSensor = nullptr;
    QLabel *leftPwm = nullptr;
    QLabel *rightPwm = nullptr;
    QDoubleSpinBox *kpSpin = nullptr;
    QDoubleSpinBox *kiSpin = nullptr;
    QDoubleSpinBox *kdSpin = nullptr;
    QPushButton *pidBtn = nullptr;

    QLabel *aiEngine = nullptr;
    QLabel *aiBadge = nullptr;
    QLabel *curBase = nullptr;
    QLabel *sugBase = nullptr;
    QLabel *aiNote = nullptr;
    QPushButton *aiApplyBtn = nullptr;

    // Đồ thị bên phải
    ErrorPlot *plot = nullptr;

    uint32_t lastSeq = UINT32_MAX;
    uint32_t lastBoot = 0;
    bool pidLoaded = false;
    QElapsedTimer timer;

    QFrame *buildTopBar() {
        auto *topBar = new QFrame;
        topBar->setObjectName("topBar");
        auto *top = new QHBoxLayout(topBar);
        top->setContentsMargins(18, 10, 18, 10);
        top->setSpacing(10);

        auto *title = makeLabel("LINE FOLLOWER CONTROL", "title");
        title->setMinimumWidth(215);
        top->addWidget(title);

        statusDot = new QLabel;
        statusDot->setFixedSize(10, 10);
        statusText = makeLabel("HC-05: Chưa kết nối");
        top->addWidget(statusDot);
        top->addWidget(statusText);
        top->addStretch(1);

        portBox = new QComboBox;
        portBox->setEditable(true);
        portBox->setMinimumWidth(135);
        baudBox = new QComboBox;
        baudBox->addItems({"9600", "19200", "38400", "115200"});

        connectBtn = new QPushButton("Kết nối");
        timeLabel = makeLabel("00:00:00", "bold");
        runBtn = new QPushButton("CHẠY");
        runBtn->setObjectName("runBtn");
        stopBtn = new QPushButton("DỪNG KHẨN");
        stopBtn->setObjectName("stopBtn");

        top->addWidget(makeLabel("Cổng:", "label"));
        top->addWidget(portBox);
        top->addWidget(makeLabel("Baud:", "label"));
        top->addWidget(baudBox);
        top->addWidget(connectBtn);
        top->addWidget(timeLabel);
        top->addWidget(runBtn);
        top->addWidget(stopBtn);
        return topBar;
    }

    QFrame *buildLeftPanel() {
        auto *leftCard = new QFrame;
        leftCard->setObjectName("card");
        leftCard->setFixedWidth(370);
        auto *left = new QVBoxLayout(leftCard);
        left->setContentsMargins(16, 14, 16, 14);
        left->setSpacing(10);

        auto addPairSection = [&](const QString &heading,
                                  const QString &l1, QLabel *&b1,
                                  const QString &l2, QLabel *&b2) {
            left->addWidget(makeLabel(heading, "section"));
            auto *row = new QHBoxLayout;
            row->setSpacing(10);
            for (const auto &item : {std::pair{l1, &b1}, std::pair{l2, &b2}}) {
                auto *col = new QVBoxLayout;
                col->setSpacing(4);
                col->addWidget(makeLabel(item.first, "label"));
                *item.second = makeValueBox();
                col->addWidget(*item.second);
                row->addLayout(col);
            }
            row->addStretch(1);
            left->addLayout(row);
        };

        addPairSection("CẢM BIẾN DÒ LINE", "Trái", leftSensor, "Phải", rightSensor);
        left->addWidget(makeLine());
        addPairSection("PWM ĐỘNG CƠ", "PWM trái", leftPwm, "PWM phải", rightPwm);
        left->addWidget(makeLine());

        left->addWidget(makeLabel("THAM SỐ PID", "section"));
        auto *pidRow = new QHBoxLayout;
        pidRow->setSpacing(8);
        auto addSpin = [&](const QString &name, double maxVal) {
            auto *col = new QVBoxLayout;
            col->setSpacing(4);
            col->addWidget(makeLabel(name, "label"));
            auto *spin = new QDoubleSpinBox;
            spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
            spin->setRange(0.0, maxVal);
            spin->setDecimals(2);
            col->addWidget(spin);
            pidRow->addLayout(col, 1);
            return spin;
        };
        kpSpin = addSpin("Kp", 200.0);
        kiSpin = addSpin("Ki", 50.0);
        kdSpin = addSpin("Kd", 100.0);
        left->addLayout(pidRow);

        pidBtn = new QPushButton("CẬP NHẬT PID");
        pidBtn->setObjectName("pidBtn");
        left->addWidget(pidBtn);
        left->addWidget(makeLine());

        auto *aiHead = new QHBoxLayout;
        aiHead->addWidget(makeLabel("AI HỖ TRỢ", "section"));
        aiEngine = makeLabel("", "muted");
        aiEngine->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        aiHead->addWidget(aiEngine, 1);
        left->addLayout(aiHead);

        auto addInfoRow = [&](const QString &titleText, QLabel *valueWidget) {
            auto *row = new QHBoxLayout;
            row->addWidget(makeLabel(titleText, "label"));
            row->addStretch(1);
            row->addWidget(valueWidget);
            left->addLayout(row);
        };
        aiBadge = new QLabel;
        curBase = makeLabel("—", "bold");
        sugBase = makeLabel("—", "accent");
        addInfoRow("Trạng thái dự đoán:", aiBadge);
        addInfoRow("PWM nền hiện tại:", curBase);
        addInfoRow("PWM nền đề xuất:", sugBase);

        aiNote = new QLabel;
        aiNote->setObjectName("aiNote");
        aiNote->setWordWrap(true);
        left->addWidget(aiNote);

        aiApplyBtn = new QPushButton("ÁP DỤNG ĐỀ XUẤT");
        aiApplyBtn->setObjectName("aiApplyBtn");
        left->addWidget(aiApplyBtn);
        left->addStretch(1);
        return leftCard;
    }

    QFrame *buildRightPanel() {
        auto *rightCard = new QFrame;
        rightCard->setObjectName("card");
        auto *right = new QVBoxLayout(rightCard);
        right->setContentsMargins(16, 14, 16, 14);
        right->setSpacing(8);
        right->addWidget(makeLabel("ĐỒ THỊ SAI SỐ PID (ERROR e)", "section"));
        plot = new ErrorPlot;
        right->addWidget(plot, 1);
        return rightCard;
    }

    void connectSignals() {
        control.changed = [this] { render(); };
        connect(connectBtn, &QPushButton::clicked, this, [this] { toggleConnection(); });
        connect(runBtn, &QPushButton::clicked, this, [this] { startRun(); });
        connect(stopBtn, &QPushButton::clicked, this, [this] { stopRun(); });
        connect(pidBtn, &QPushButton::clicked, this, [this] {
            control.setPID(kpSpin->value(), kiSpin->value(), kdSpin->value());
        });
        connect(aiApplyBtn, &QPushButton::clicked, this, [this] { control.apply(); });
    }

    void loadPorts() {
        portBox->clear();
        for (const auto &info : QSerialPortInfo::availablePorts()) {
            portBox->addItem(info.portName(), info.portName());
        }
        portBox->addItem("DEMO (Giả lập)", "DEMO");
    }

    QString chosenPort() const {
        const int idx = portBox->findText(portBox->currentText().trimmed());
        return idx >= 0 ? portBox->itemData(idx).toString() : portBox->currentText().trimmed();
    }

    void toggleConnection() {
        if (control.connected()) {
            control.disconnectSource();
            render();
            return;
        }
        QString error;
        pidLoaded = false;
        lastSeq = UINT32_MAX;
        if (!control.connectSource(chosenPort(), baudBox->currentText().toInt(), error)) {
            QMessageBox::warning(this, "Kết nối", error);
            return;
        }
        if (control.source().isSimulation()) {
            control.source().scenario = 1;
            control.source().demoBase(100);
        }
        plot->clear();
        render();
    }

    void startRun() {
        if (!control.connected()) {
            return;
        }
        if (control.source().isSimulation()) {
            control.source().demoRun(true);
        }
        control.startRun(control.source().isSimulation() ? "demo" : "hc05");
        timer.restart();
        render();
    }

    void stopRun() {
        if (control.connected() && control.source().isSimulation()) {
            control.source().demoRun(false);
        }
        control.endRun("stop");
        render();
    }

    void updateStatusIndicator(bool connected, bool demo, bool fresh) {
        const char *color = "#94A3B8";
        QString text = "HC-05: Chưa kết nối";
        if (connected && demo) {
            color = "#3B82F6";
            text = "Chế độ: Giả lập (DEMO)";
        } else if (connected && fresh) {
            color = "#22C55E";
            text = "HC-05: Đã kết nối";
        } else if (connected) {
            color = "#F59E0B";
            text = "HC-05: Chờ dữ liệu...";
        }
        statusDot->setStyleSheet(QString("background:%1; border-radius:5px;").arg(color));
        statusText->setText(text);
    }

    void updateBadge(const QString &text, const char *bg, const char *fg) {
        aiBadge->setText(text);
        aiBadge->setStyleSheet(
            QString("background:%1; color:%2; border-radius:4px; padding:2px 8px; font-weight:600;").arg(bg, fg));
    }

    void updateAiSection(bool connected, bool fresh, bool running, bool hasAi) {
        const auto &s = control.latest;
        const auto &d = control.decision;

        aiEngine->setText(control.engineName());
        if (!connected) {
            updateBadge("Chờ kết nối", "#F1F5F9", "#475569");
        } else if (!running) {
            updateBadge("Xe đang dừng", "#F1F5F9", "#475569");
        } else if (!hasAi) {
            updateBadge("Đang thu thập", "#F1F5F9", "#334155");
        } else if (d.prediction.state == lf::State::Stable) {
            updateBadge(stateName(d.prediction.state), "#E0F2FE", "#0369A1");
        } else if (d.prediction.state == lf::State::Oscillating) {
            updateBadge(stateName(d.prediction.state), "#DCEBFE", "#1E40AF");
        } else {
            updateBadge(stateName(d.prediction.state), "#FEE2E2", "#B91C1C");
        }

        curBase->setText(fresh ? QString("%1 / 255").arg(s.base) : "—");
        sugBase->setText(hasAi ? QString("%1 / 255").arg(d.suggested) : "—");
        aiNote->setText(!control.warning.isEmpty() ? control.warning :
                        hasAi ? QString::fromStdString(d.prediction.reason) : control.quality());
        aiApplyBtn->setEnabled(control.canApply());
    }

    void render() {
        const bool connected = control.connected();
        const bool fresh = control.fresh();
        const bool demo = control.source().isSimulation();
        const bool active = control.active();
        const auto &s = control.latest;
        const auto &d = control.decision;
        const bool running = fresh && s.mode != lf::ModeStopped;
        const bool hasAi = running && d.features.valid && d.prediction.state != lf::State::Unknown;

        updateStatusIndicator(connected, demo, fresh);
        connectBtn->setText(connected ? "Ngắt kết nối" : "Kết nối");
        portBox->setEnabled(!connected);
        baudBox->setEnabled(!connected);

        if (active && timer.isValid()) {
            const qint64 sec = timer.elapsed() / 1000;
            timeLabel->setText(QString("%1:%2:%3")
                .arg(sec / 3600, 2, 10, QChar('0'))
                .arg((sec % 3600) / 60, 2, 10, QChar('0'))
                .arg(sec % 60, 2, 10, QChar('0')));
        } else if (!connected) {
            timeLabel->setText("00:00:00");
        }

        runBtn->setEnabled(connected && fresh && !active);
        stopBtn->setEnabled(connected && (active || (demo && running)));

        leftSensor->setText(fresh ? QString::number(s.left) : "—");
        rightSensor->setText(fresh ? QString::number(s.right) : "—");
        leftPwm->setText(fresh ? QString::number(s.pwmL) : "—");
        rightPwm->setText(fresh ? QString::number(s.pwmR) : "—");

        if (fresh) {
            if (!pidLoaded) {
                QSignalBlocker b1(kpSpin), b2(kiSpin), b3(kdSpin);
                kpSpin->setValue(s.kp);
                kiSpin->setValue(s.ki);
                kdSpin->setValue(s.kd);
                pidLoaded = true;
            }
            if (s.seq != lastSeq || s.boot != lastBoot) {
                if (s.boot != lastBoot) {
                    plot->clear();
                }
                plot->append(s.t / 1000.0, s.error);
                lastSeq = s.seq;
                lastBoot = s.boot;
            }
        }
        for (auto *spin : {kpSpin, kiSpin, kdSpin}) {
            spin->setEnabled(fresh);
        }
        pidBtn->setEnabled(fresh);

        updateAiSection(connected, fresh, running, hasAi);
    }

public:
    Simulator() {
        setWindowTitle("LINE FOLLOWER CONTROL");
        resize(1280, 720);
        setMinimumSize(1120, 620);
        setObjectName("simulator");
        setStyleSheet(kLightStyleSheet);

        auto *root = new QVBoxLayout(this);
        root->setContentsMargins(0, 0, 0, 0);
        root->setSpacing(0);
        root->addWidget(buildTopBar());

        auto *body = new QHBoxLayout;
        body->setContentsMargins(16, 14, 16, 16);
        body->setSpacing(14);
        body->addWidget(buildLeftPanel());
        body->addWidget(buildRightPanel(), 1);
        root->addLayout(body, 1);

        connectSignals();
        loadPorts();
        render();
    }

    ~Simulator() override {
        control.changed = {};
        control.endRun("window_closed");
    }

    void smoke(const QString &dir) {
        control.storageRoot = dir + "/runs-" + QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss-zzz");
        QDir().mkpath(dir);
        auto capture = [this, dir](const QString &name) {
            QApplication::processEvents();
            if (!grab().save(dir + "/" + name + ".png")) {
                qFatal("Screenshot failed");
            }
        };

        QTimer::singleShot(0, this, [this, capture] {
            capture("01-disconnected");
            portBox->setCurrentIndex(portBox->findData("DEMO"));
            connectBtn->click();
        });
        QTimer::singleShot(300, this, [this] {
            runBtn->click();
            kpSpin->setValue(30.0);
            kdSpin->setValue(2.0);
            pidBtn->click();
        });
        QTimer::singleShot(5600, this, [this, capture] {
            if (!control.canApply() || plot->isEmpty()) {
                qFatal("AI proposal or plot failed");
            }
            capture("gui_preview");
            aiApplyBtn->click();
        });
        QTimer::singleShot(6300, this, [this, capture] {
            if (control.latest.base != 95) {
                qFatal("PWM apply failed");
            }
            stopBtn->click();
            capture("02-stopped");
            connectBtn->click();
            control.flush();
            QApplication::quit();
        });
    }
};

int runSimulator(QApplication &app) {
    Simulator window;
    window.show();
    const auto args = app.arguments();
    const int idx = args.indexOf("--smoke-test");
    if (idx >= 0 && idx + 1 < args.size()) {
        window.smoke(args[idx + 1]);
    }
    return app.exec();
}
