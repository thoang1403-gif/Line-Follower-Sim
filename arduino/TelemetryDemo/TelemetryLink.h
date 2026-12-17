#pragma once

#include <Arduino.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Chỉ dùng HardwareSerial; không dùng SoftwareSerial vì sẽ chặn truyền không đồng bộ.
struct Telemetry {
    uint32_t boot = 1;
    uint32_t seq = 0;
    uint32_t tick = 0;
    uint32_t losses = 0;
    uint32_t lastLoss = 0;
    int left = 0;
    int right = 0;
    int pwmL = 0;
    int pwmR = 0;
    int base = 100;
    int mode = 0;
    long errorMilli = 0;
    long pidMilli = 0;
    long kpMilli = 30000;
    long kiMilli = 0;
    long kdMilli = 2000;
    bool synthetic = true;
};

class TelemetryLink {
    static constexpr int kRxBudget = 16;
    static constexpr int kTxBudget = 16;
    static constexpr uint32_t kHeartbeatTimeoutMs = 1500;
    static constexpr int kPwmMin = 20;
    static constexpr int kPwmMax = 180;
    static constexpr int kPwmMaxStep = 10;
    static constexpr uint32_t kPwmCooldownMs = 3000;
    static constexpr long kMaxKpMilli = 200000L;
    static constexpr long kMaxKiMilli = 50000L;
    static constexpr long kMaxKdMilli = 100000L;

    HardwareSerial &port;
    char rx[96] = {};
    char tx[240] = {};
    char ack[70] = {};
    uint16_t rn = 0;
    uint16_t tn = 0;
    uint16_t pos = 0;
    bool dropping = false;
    bool remote = false;
    bool hadCommand = false;
    uint32_t heartbeat = 0;
    uint32_t lastAdjust = 0;
    uint32_t lastEmit = 0;
    uint32_t lastId = 0;
    int lastTarget = 0;
    uint16_t period;

    static uint16_t crc(const char *s) {
        uint16_t c = 0xffff;
        while (*s) {
            c ^= uint16_t(uint8_t(*s++)) << 8;
            for (int i = 0; i < 8; ++i) {
                c = (c & 0x8000) ? uint16_t((c << 1) ^ 0x1021) : uint16_t(c << 1);
            }
        }
        return c;
    }

    static void seal(char *b, size_t cap) {
        const size_t n = strlen(b);
        const uint16_t c = crc(b);
        snprintf(b + n, cap - n, "*%04X\n", unsigned(c));
    }

    bool verifyFrameCrc() {
        char *star = strrchr(rx, '*');
        if (!star || strlen(star) != 5) {
            return false;
        }
        char *end = nullptr;
        const unsigned long checksum = strtoul(star + 1, &end, 16);
        if (!end || *end) {
            return false;
        }
        *star = 0;
        return checksum == crc(rx);
    }

    void sendAck(unsigned long id, int code, int base, const char *op) {
        snprintf(ack, sizeof(ack), "A,1,%lu,%d,%d,%s", id, code, base, op);
        seal(ack, sizeof(ack));
    }

    void handlePidCommand(Telemetry &s, uint32_t now, unsigned long id,
                          long kpm, long kim, long kdm) {
        int code = 0;
        if (kpm < 0 || kpm > kMaxKpMilli ||
            kim < 0 || kim > kMaxKiMilli ||
            kdm < 0 || kdm > kMaxKdMilli) {
            code = 1;
        } else if (stopRequested) {
            code = 2;
        } else {
            s.kpMilli = kpm;
            s.kiMilli = kim;
            s.kdMilli = kdm;
            remote = true;
            heartbeat = now;
        }
        sendAck(id, code, s.base, "PID");
    }

    void handlePwmCommand(Telemetry &s, uint32_t now, unsigned long id, int target) {
        int code = 0;
        if (target < kPwmMin || target > kPwmMax || abs(target - s.base) > kPwmMaxStep) {
            code = 1;
        } else if (s.mode != 1) {
            code = 2;
        } else if (hadCommand && id == lastId) {
            code = (target == lastTarget && s.base == target) ? 0 : 4;
        } else if (hadCommand && uint32_t(now - lastAdjust) < kPwmCooldownMs) {
            code = 3;
        } else {
            s.base = target;
            lastAdjust = now;
            lastId = id;
            lastTarget = target;
            hadCommand = true;
            remote = true;
            heartbeat = now;
        }
        sendAck(id, code, s.base, "PWM");
    }

    void parse(Telemetry &s, uint32_t now) {
        if (!verifyFrameCrc()) {
            return;
        }

        unsigned long id = 0;
        long kpm = 0, kim = 0, kdm = 0;
        char extra = 0;
        if (sscanf(rx, "C,1,%lu,PID,%ld,%ld,%ld%c", &id, &kpm, &kim, &kdm, &extra) == 4) {
            handlePidCommand(s, now, id, kpm, kim, kdm);
            return;
        }

        int target = 0;
        char op[8] = {};
        if (sscanf(rx, "C,1,%lu,%7[^,],%d%c", &id, op, &target, &extra) != 3) {
            return;
        }
        if (!strcmp(op, "PING")) {
            heartbeat = now;
            remote = true;
            return;
        }
        if (!strcmp(op, "PWM")) {
            handlePwmCommand(s, now, id, target);
        }
    }

    void readIncoming(Telemetry &s, uint32_t now) {
        for (int budget = 0; budget < kRxBudget && port.available(); ++budget) {
            const char c = char(port.read());
            if (c == '\n') {
                if (!dropping) {
                    rx[rn] = 0;
                    parse(s, now);
                }
                rn = 0;
                dropping = false;
            } else if (c != '\r' && !dropping) {
                if (rn + 1 >= sizeof(rx)) {
                    dropping = true;
                    rn = 0;
                } else {
                    rx[rn++] = c;
                }
            }
        }
    }

    void prepareNextTx(Telemetry &s, uint32_t now) {
        if (pos < tn) {
            return;
        }
        pos = 0;
        tn = 0;
        if (ack[0]) {
            strncpy(tx, ack, sizeof(tx));
            ack[0] = 0;
            tn = strlen(tx);
        } else if (uint32_t(now - lastEmit) >= period) {
            lastEmit = now;
            s.tick = now;
            ++s.seq;
            const int n = snprintf(
                tx,
                sizeof(tx),
                "T,1,%lu,%lu,%lu,%d,%d,%ld,%ld,%d,%d,%d,%d,%ld,%ld,%ld,%lu,%lu,%d",
                (unsigned long)s.boot, (unsigned long)s.seq, (unsigned long)s.tick,
                s.left, s.right, s.errorMilli, s.pidMilli,
                s.pwmL, s.pwmR, s.base, s.mode,
                s.kpMilli, s.kiMilli, s.kdMilli,
                (unsigned long)s.losses, (unsigned long)s.lastLoss,
                s.synthetic ? 0 : 1);
            if (n > 0 && n < int(sizeof(tx)) - 7) {
                seal(tx, sizeof(tx));
                tn = strlen(tx);
            }
        }
    }

    void writeOutgoing() {
        const int available = port.availableForWrite();
        const int remaining = tn - pos;
        int n = (available < remaining) ? available : remaining;
        if (n > kTxBudget) {
            n = kTxBudget;
        }
        if (n > 0) {
            pos += port.write(reinterpret_cast<const uint8_t *>(tx + pos), size_t(n));
        }
    }

public:
    explicit TelemetryLink(HardwareSerial &p, uint16_t periodMs = 100)
        : port(p), period(periodMs) {}

    // Gọi thường xuyên SAU bước PID đến hạn; mỗi lượt chỉ đọc/ghi tối đa 16 byte.
    // Mất kết nối yêu cầu DỪNG, tuyệt đối không tăng PWM về giá trị mặc định.
    bool stopRequested = false;

    void poll(Telemetry &s, uint32_t now) {
        readIncoming(s, now);
        if (remote && uint32_t(now - heartbeat) > kHeartbeatTimeoutMs) {
            stopRequested = true;
            remote = false;
        }
        prepareNextTx(s, now);
        writeOutgoing();
    }
};
