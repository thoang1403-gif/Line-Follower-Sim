#include <Arduino.h>
#include <EEPROM.h>
#include <math.h>
#include "TelemetryLink.h"

#define LeftSensor 13
#define RightSensor 12

#define ENA 3
#define ENB 11

#define In1 5
#define In2 6
#define In3 9
#define In4 10

Telemetry telemetry;
TelemetryLink telemetryLink(Serial, 200); // HC-06: 9600 baud, telemetry 5 Hz.
const int bootIdAddress = 0;            // EEPROM bytes 0..3, written only in setup().

int basePWM = 70;
float Kp = 25.0f;
float Ki = 0.0f;
float Kd = 0.0f;

float integral = 0.0f;
float previousError = 0.0f;
bool hasPreviousError = false;

const unsigned long controlPeriodMs = 10;
unsigned long lastControlMs = 0;

void ResetPID() {
    integral = 0.0f;
    previousError = 0.0f;
    hasPreviousError = false;
}

void Stop() {
    analogWrite(ENA, 0);
    analogWrite(ENB, 0);
    digitalWrite(In1, LOW);
    digitalWrite(In2, LOW);
    digitalWrite(In3, LOW);
    digitalWrite(In4, LOW);
    telemetry.pwmL = 0;
    telemetry.pwmR = 0;
    telemetry.pidMilli = 0;
    telemetry.mode = 0;
}

void setForwardPWM(int leftPWM, int rightPWM) {
    leftPWM = constrain(leftPWM, 0, 255);
    rightPWM = constrain(rightPWM, 0, 255);

    digitalWrite(In1, LOW);
    digitalWrite(In2, HIGH);
    digitalWrite(In3, LOW);
    digitalWrite(In4, HIGH);

    analogWrite(ENA, leftPWM);
    analogWrite(ENB, rightPWM);
    telemetry.pwmL = leftPWM;
    telemetry.pwmR = rightPWM;
    telemetry.mode = 1;
}

float calculatePID(float error, float dt) {
    float derivative = 0.0f;
    if (hasPreviousError) {
        derivative = (error - previousError) / dt;
    }

    // Chỉ tích lũy khi Ki khác 0 để tránh windup khi tắt thành phần I.
    if (Ki != 0.0f) {
        integral += error * dt;
        integral = constrain(integral, -5.0f, 5.0f);
    } else {
        integral = 0.0f;
    }

    const float u = Kp * error + Ki * integral + Kd * derivative;
    previousError = error;
    hasPreviousError = true;
    return u;
}

static void initBootId() {
    uint32_t boot = 0;
    EEPROM.get(bootIdAddress, boot);
    boot = (boot == 0xffffffffUL) ? 1 : (boot + 1);
    EEPROM.put(bootIdAddress, boot);

    telemetry.boot = boot;
    telemetry.synthetic = false;
    telemetry.base = basePWM;
    telemetry.kpMilli = lroundf(Kp * 1000.0f);
    telemetry.kiMilli = lroundf(Ki * 1000.0f);
    telemetry.kdMilli = lroundf(Kd * 1000.0f);
    // Chưa có thuật toán xác nhận mất/tìm line trên firmware này.
    telemetry.losses = 0;
    telemetry.lastLoss = 0;
}

static void syncControlTargets() {
    // poll() giữ mục tiêu mới đã xác thực; bước PID kế tiếp mới áp dụng.
    basePWM = telemetry.base;
    const float newKp = telemetry.kpMilli / 1000.0f;
    const float newKi = telemetry.kiMilli / 1000.0f;
    const float newKd = telemetry.kdMilli / 1000.0f;
    if (newKp != Kp || newKi != Ki || newKd != Kd) {
        Kp = newKp;
        Ki = newKi;
        Kd = newKd;
        ResetPID();
    }
}

void setup() {
    pinMode(LeftSensor, INPUT);
    pinMode(RightSensor, INPUT);
    pinMode(In1, OUTPUT);
    pinMode(In2, OUTPUT);
    pinMode(In3, OUTPUT);
    pinMode(In4, OUTPUT);
    pinMode(ENA, OUTPUT);
    pinMode(ENB, OUTPUT);

    digitalWrite(In1, LOW);
    digitalWrite(In2, LOW);
    digitalWrite(In3, LOW);
    digitalWrite(In4, LOW);
    digitalWrite(ENA, LOW);
    digitalWrite(ENB, LOW);

    Serial.begin(9600);
    initBootId();
}

void controlStep(unsigned long elapsed) {
    syncControlTargets();
    const float dt = elapsed / 1000.0f; // giay

    const int leftVal = digitalRead(LeftSensor);
    const int rightVal = digitalRead(RightSensor);
    telemetry.left = leftVal;
    telemetry.right = rightVal;

    // Quy ước error: 0-0 -> 0; 1-0 -> -1 (rẽ trái); 0-1 -> +1 (rẽ phải).
    const float error = static_cast<float>(rightVal - leftVal);
    telemetry.errorMilli = lroundf(error * 1000.0f);

    // Dừng nếu watchdog đã khóa phiên hoặc cả 2 cảm biến cùng HIGH.
    if (telemetryLink.stopRequested || (leftVal == HIGH && rightVal == HIGH)) {
        Stop();
        ResetPID();
        return;
    }

    const float maxCorrection = (basePWM < 255 - basePWM) ? basePWM : (255 - basePWM);
    const float u = constrain(calculatePID(error, dt), -maxCorrection, maxCorrection);
    telemetry.pidMilli = lroundf(u * 1000.0f);

    const int leftPWM = static_cast<int>(basePWM + u);
    const int rightPWM = static_cast<int>(basePWM - u);
    setForwardPWM(leftPWM, rightPWM);
}

void loop() {
    const unsigned long now = millis();
    const unsigned long elapsed = now - lastControlMs;
    if (elapsed >= controlPeriodMs) {
        lastControlMs = now;
        controlStep(elapsed);
    }

    // Luôn phục vụ UART kể cả giữa 2 nhịp PID và khi dừng; không chặn vòng lặp.
    telemetryLink.poll(telemetry, millis());
    if (telemetryLink.stopRequested) {
        Stop();
        ResetPID();
    }
}
