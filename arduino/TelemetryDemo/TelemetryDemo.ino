#include "TelemetryLink.h"
#include <EEPROM.h>

Telemetry data;
TelemetryLink link(Serial, 100);
uint32_t lastControl = 0;

void setup() {
    Serial.begin(38400);

    uint32_t boot = 0;
    EEPROM.get(0, boot);
    boot = (boot == 0xffffffffUL || boot == 0) ? 1 : (boot + 1);
    EEPROM.put(0, boot);

    data.boot = boot;
    data.synthetic = true;
    data.mode = 1;
}

void loop() {
    const uint32_t now = millis();
    if (uint32_t(now - lastControl) >= 10) {
        lastControl = now;
        // TEST ONLY: không chạm chân động cơ; dữ liệu hoàn toàn giả lập.
        data.left = (now / 500) % 2;
        data.right = 1 - data.left;
        data.errorMilli = (data.right - data.left) * 1000L;
        data.pidMilli = data.errorMilli * 30;
        data.pwmL = constrain(data.base + data.pidMilli / 1000, 0, 255);
        data.pwmR = constrain(data.base - data.pidMilli / 1000, 0, 255);
        if (link.stopRequested) {
            data.mode = 0;
            data.pwmL = 0;
            data.pwmR = 0;
        }
    }
    link.poll(data, now);
}
