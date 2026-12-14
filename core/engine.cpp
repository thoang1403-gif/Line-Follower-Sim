#include "engine.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <system_error>

namespace lf {

namespace {

// Hằng số giao thức & giới hạn an toàn
constexpr size_t MaxLineLength       = 255;
constexpr size_t TelemetryFieldCount = 19;
constexpr size_t AckFieldCount       = 6;
constexpr size_t MaxSplitFields      = 24;
constexpr size_t MaxWindowSamples    = 512;
constexpr size_t MinFeatureSamples   = 8;
constexpr int    WindowToleranceMs   = 250;
constexpr int    MaxTreeDepth        = 8;
constexpr size_t MaxTreeNodes        = 255;
constexpr uint32_t HalfUint32Range   = 0x80000000U; // Ngưỡng phát hiện số âm khi trừ vòng uint32
constexpr double MilliScale          = 1000.0;

// Tách chuỗi theo dấu phẩy không cấp phát bộ nhớ động (zero-allocation)
size_t splitCsvView(std::string_view text, std::array<std::string_view, MaxSplitFields>& out) {
    if (text.empty()) {
        return 0;
    }

    size_t count = 0;
    size_t pos   = 0;

    while (pos <= text.size() && count < out.size()) {
        const size_t comma = text.find(',', pos);
        if (comma == std::string_view::npos) {
            out[count++] = text.substr(pos);
            break;
        }
        out[count++] = text.substr(pos, comma - pos);
        pos          = comma + 1;
        // Khớp hành vi std::getline: bỏ qua token rỗng nếu dấu phẩy nằm sát cuối dòng
        if (pos == text.size()) {
            break;
        }
    }
    return count;
}

// Đọc số nguyên an toàn trong đoạn [minVal, maxVal] không dùng ngoại lệ (zero-exception)
bool parseInt64(std::string_view token, int64_t minVal, int64_t maxVal, int64_t& result) {
    if (token.empty()) {
        return false;
    }

    int64_t value = 0;
    const char* begin = token.data();
    const char* end   = begin + token.size();
    const auto [ptr, ec] = std::from_chars(begin, end, value, 10);

    if (ec != std::errc{} || ptr != end || value < minVal || value > maxVal) {
        return false;
    }

    result = value;
    return true;
}

// Đọc mã CRC 4 ký tự hệ thập lục phân (hex)
bool parseHex16(std::string_view token, uint16_t& result) {
    if (token.size() != 4) {
        return false;
    }

    uint32_t value = 0;
    const char* begin = token.data();
    const char* end   = begin + token.size();
    const auto [ptr, ec] = std::from_chars(begin, end, value, 16);

    if (ec != std::errc{} || ptr != end || value > 0xFFFFU) {
        return false;
    }

    result = static_cast<uint16_t>(value);
    return true;
}

// Giải mã gói Telemetry (19 trường: T,1,boot,seq,tick,...)
bool decodeTelemetry(const std::array<std::string_view, MaxSplitFields>& fields,
                     std::string_view rawFrame,
                     Sample& out) {
    int64_t boot = 0, seq = 0, tick = 0, left = 0, right = 0;
    int64_t errorMilli = 0, outputMilli = 0;
    int64_t pwmL = 0, pwmR = 0, base = 0, mode = 0;
    int64_t kpMilli = 0, kiMilli = 0, kdMilli = 0;
    int64_t losses = 0, lastLoss = 0, hardwareFlag = 0;

    const bool ok =
        parseInt64(fields[2],  1,          UINT32_MAX, boot)        &&
        parseInt64(fields[3],  0,          UINT32_MAX, seq)         &&
        parseInt64(fields[4],  0,          UINT32_MAX, tick)        &&
        parseInt64(fields[5],  0,          1,          left)        &&
        parseInt64(fields[6],  0,          1,          right)       &&
        parseInt64(fields[7],  -1000000,   1000000,    errorMilli)  &&
        parseInt64(fields[8],  -255000,    255000,     outputMilli) &&
        parseInt64(fields[9],  0,          255,        pwmL)        &&
        parseInt64(fields[10], 0,          255,        pwmR)        &&
        parseInt64(fields[11], 0,          255,        base)        &&
        parseInt64(fields[12], 0,          2,          mode)        &&
        parseInt64(fields[13], 0,          1000000,    kpMilli)     &&
        parseInt64(fields[14], 0,          1000000,    kiMilli)     &&
        parseInt64(fields[15], 0,          1000000,    kdMilli)     &&
        parseInt64(fields[16], 0,          UINT32_MAX, losses)      &&
        parseInt64(fields[17], 0,          UINT32_MAX, lastLoss)    &&
        parseInt64(fields[18], 0,          1,          hardwareFlag);

    if (!ok) {
        return false;
    }

    Sample sample;
    sample.boot      = static_cast<uint32_t>(boot);
    sample.seq       = static_cast<uint32_t>(seq);
    sample.tick      = static_cast<uint32_t>(tick);
    sample.left      = static_cast<int>(left);
    sample.right     = static_cast<int>(right);
    sample.error     = static_cast<double>(errorMilli) / MilliScale;
    sample.output    = static_cast<double>(outputMilli) / MilliScale;
    sample.pwmL      = static_cast<int>(pwmL);
    sample.pwmR      = static_cast<int>(pwmR);
    sample.base      = static_cast<int>(base);
    sample.mode      = static_cast<int>(mode);
    sample.kp        = static_cast<double>(kpMilli) / MilliScale;
    sample.ki        = static_cast<double>(kiMilli) / MilliScale;
    sample.kd        = static_cast<double>(kdMilli) / MilliScale;
    sample.losses    = static_cast<uint32_t>(losses);
    sample.lastLoss  = static_cast<uint32_t>(lastLoss);
    sample.synthetic = (hardwareFlag == 0);
    sample.wire.assign(rawFrame.data(), rawFrame.size());

    out = std::move(sample);
    return true;
}

// Giải mã gói phản hồi lệnh Ack (6 trường: A,1,id,code,base,PWM|PID)
bool decodeAck(const std::array<std::string_view, MaxSplitFields>& fields, Ack& out) {
    if (fields[5] != "PWM" && fields[5] != "PID") {
        return false;
    }

    int64_t id = 0, code = 0, base = 0;
    const bool ok =
        parseInt64(fields[2], 0, UINT32_MAX, id)   &&
        parseInt64(fields[3], 0, 4,          code) &&
        parseInt64(fields[4], 0, 255,        base);

    if (!ok) {
        return false;
    }

    out.id   = static_cast<uint32_t>(id);
    out.code = static_cast<int>(code);
    out.base = static_cast<int>(base);
    out.op.assign(fields[5].data(), fields[5].size());
    return true;
}

// Kiểm tra xem mẫu mới có làm gián đoạn điều kiện vận hành của cửa sổ trượt không
bool shouldResetWindow(const Sample& prev, const Sample& next, int maxGapMs) {
    const int64_t dt           = next.t - prev.t;
    const bool timeBroken      = (next.boot != prev.boot) || (dt <= 0) || (dt > maxGapMs);
    const bool pidChanged      = (next.kp != prev.kp) || (next.ki != prev.ki) || (next.kd != prev.kd);
    const bool speedChanged    = (next.base != prev.base);
    const bool stopModeChanged = ((next.mode == ModeStopped) != (prev.mode == ModeStopped));

    return timeBroken || pidChanged || speedChanged || stopModeChanged;
}

// Đệ quy kiểm tra cấu trúc cây quyết định (không chu trình, độ sâu <= 8, chỉ số hợp lệ)
bool validateTreeNode(const std::vector<Node>& nodes,
                      int nodeIndex,
                      int depth,
                      std::vector<uint8_t>& visited) {
    if (nodeIndex < 0 || nodeIndex >= static_cast<int>(nodes.size())) {
        return false;
    }
    if (depth > MaxTreeDepth || visited[nodeIndex] != 0) {
        return false;
    }

    visited[nodeIndex] = 1;
    const Node& node   = nodes[nodeIndex];

    if (node.isLeaf()) {
        const bool validLabel = (node.label >= 0 && node.label <= 2);
        const bool noChildren = (node.left == -1 && node.right == -1);
        return validLabel && noChildren;
    }

    const bool validFeature = (node.feature >= 0 && node.feature < FeatureCount);
    if (!validFeature || !std::isfinite(node.threshold)) {
        return false;
    }

    return validateTreeNode(nodes, node.left, depth + 1, visited) &&
           validateTreeNode(nodes, node.right, depth + 1, visited);
}

} // namespace

// ============================================================================
// 1. Tiện ích trạng thái & Đóng gói giao thức
// ============================================================================

const char* stateKey(State state) {
    switch (state) {
        case State::Stable:      return "stable";
        case State::Oscillating: return "oscillating";
        case State::Risk:        return "risk";
        default:                 return "unknown";
    }
}

// Thuật toán CRC-16/CCITT-FALSE (khởi tạo 0xFFFF, đa thức 0x1021)
uint16_t crc16(std::string_view data) {
    uint16_t crc = 0xFFFF;
    for (unsigned char byte : data) {
        crc ^= static_cast<uint16_t>(byte) << 8;
        for (int bit = 0; bit < 8; ++bit) {
            if (crc & 0x8000) {
                crc = static_cast<uint16_t>((crc << 1) ^ 0x1021);
            } else {
                crc = static_cast<uint16_t>(crc << 1);
            }
        }
    }
    return crc;
}

std::string frame(std::string_view body) {
    char suffix[8];
    std::snprintf(suffix, sizeof(suffix), "*%04X\n", crc16(body));

    std::string out;
    out.reserve(body.size() + 6);
    out.append(body.data(), body.size());
    out.append(suffix, 6);
    return out;
}

std::string encode(const Sample& sample) {
    char body[256];
    const int len = std::snprintf(
        body,
        sizeof(body),
        "T,1,%u,%u,%u,%d,%d,%ld,%ld,%d,%d,%d,%d,%ld,%ld,%ld,%u,%u,%d",
        sample.boot,
        sample.seq,
        sample.tick,
        sample.left,
        sample.right,
        std::lround(sample.error * MilliScale),
        std::lround(sample.output * MilliScale),
        sample.pwmL,
        sample.pwmR,
        sample.base,
        sample.mode,
        std::lround(sample.kp * MilliScale),
        std::lround(sample.ki * MilliScale),
        std::lround(sample.kd * MilliScale),
        sample.losses,
        sample.lastLoss,
        sample.synthetic ? 0 : 1
    );

    return frame(std::string_view(body, len > 0 ? static_cast<size_t>(len) : 0));
}

std::string command(uint32_t id, const std::string& op, int value) {
    std::string body;
    body.reserve(32);
    body += "C,1,";
    body += std::to_string(id);
    body += ',';
    body += op;
    body += ',';
    body += std::to_string(value);
    return frame(body);
}

std::string commandPID(uint32_t id, double kp, double ki, double kd) {
    char body[80];
    const int len = std::snprintf(
        body,
        sizeof(body),
        "C,1,%u,PID,%ld,%ld,%ld",
        id,
        std::lround(kp * MilliScale),
        std::lround(ki * MilliScale),
        std::lround(kd * MilliScale)
    );
    return frame(std::string_view(body, len > 0 ? static_cast<size_t>(len) : 0));
}

// ============================================================================
// 2. Bộ giải mã luồng dữ liệu nối tiếp (Decoder)
// ============================================================================

Decoder::Decoder() {
    buffer.reserve(MaxLineLength);
}

void Decoder::reset() {
    buffer.clear();
    discard = false;
    errors  = 0;
}

void Decoder::feed(std::string_view bytes) {
    for (char ch : bytes) {
        if (ch == '\n') {
            if (!discard && !buffer.empty()) {
                parseLine(buffer);
            }
            buffer.clear();
            discard = false;
        } else if (!discard) {
            if (buffer.size() >= MaxLineLength) {
                ++errors;
                discard = true;
                buffer.clear();
            } else {
                buffer.push_back(ch);
            }
        }
    }
}

void Decoder::parseLine(std::string_view rawLine) {
    if (!rawLine.empty() && rawLine.back() == '\r') {
        rawLine.remove_suffix(1);
    }

    // 1. Tách và kiểm tra mã kiểm tra lỗi CRC16 ở cuối khung (*XXXX)
    const size_t starPos = rawLine.rfind('*');
    if (starPos == std::string_view::npos || rawLine.size() - starPos != 5) {
        ++errors;
        return;
    }

    const std::string_view payload = rawLine.substr(0, starPos);
    const std::string_view crcHex  = rawLine.substr(starPos + 1, 4);

    uint16_t expectedCrc = 0;
    if (!parseHex16(crcHex, expectedCrc) || expectedCrc != crc16(payload)) {
        ++errors;
        return;
    }

    // 2. Tách các trường CSV và kiểm tra phiên bản giao thức (= "1")
    std::array<std::string_view, MaxSplitFields> fields;
    const size_t fieldCount = splitCsvView(payload, fields);
    if (fieldCount < 2 || fields[1] != "1") {
        ++errors;
        return;
    }

    // 3. Phân loại theo nhãn đầu dòng: 'T' (Telemetry) hoặc 'A' (Ack)
    if (fields[0] == "T" && fieldCount == TelemetryFieldCount) {
        Sample parsed;
        if (!decodeTelemetry(fields, rawLine, parsed)) {
            ++errors;
            return;
        }
        if (sample) {
            sample(std::move(parsed));
        }
    } else if (fields[0] == "A" && fieldCount == AckFieldCount) {
        Ack parsed;
        if (!decodeAck(fields, parsed)) {
            ++errors;
            return;
        }
        if (ack) {
            ack(parsed);
        }
    } else {
        ++errors;
    }
}

// ============================================================================
// 3. Đồng bộ thời gian (Timeline) & Cửa sổ dữ liệu (Window)
// ============================================================================

void Timeline::reset() {
    initialized = false;
    missing     = 0;
}

int Timeline::accept(Sample& sample) {
    int status = 1;

    if (!initialized || sample.boot != previous.boot) {
        status      = initialized ? 2 : 1; // 2 = mạch vừa khởi động sang phiên mới
        sample.t    = sample.tick;
        initialized = true;
    } else {
        // Phép trừ uint32 xử lý tự nhiên trường hợp tràn số (rollover) trên Arduino
        const uint32_t seqStep  = sample.seq - previous.seq;
        const uint32_t tickStep = sample.tick - previous.tick;

        const bool outOfOrderOrDuplicate =
            (seqStep == 0)  || (seqStep >= HalfUint32Range) ||
            (tickStep == 0) || (tickStep >= HalfUint32Range);

        if (outOfOrderOrDuplicate) {
            return 0;
        }

        sample.t = previous.t + tickStep;
        missing += (seqStep - 1);
    }

    previous = sample;
    return status;
}

void Window::push(const Sample& sample) {
    if (!data.empty() && shouldResetWindow(data.back(), sample, cfg.maxGapMs)) {
        data.clear();
    }

    data.push_back(sample);

    while (!data.empty() &&
           (sample.t - data.front().t > cfg.windowMs || data.size() > MaxWindowSamples)) {
        data.pop_front();
    }
}

// ============================================================================
// 4. Trích xuất 9 đặc trưng hành vi từ cửa sổ thời gian
// ============================================================================

Features extract(const std::deque<Sample>& window, const FeatureConfig& cfg) {
    Features result;

    if (window.size() < MinFeatureSamples) {
        result.reason = "Chưa đủ mẫu (tối thiểu 8)";
        return result;
    }

    result.start = window.front().t;
    result.end   = window.back().t;

    const int64_t durationMs = result.end - result.start;
    if (durationMs < cfg.windowMs - WindowToleranceMs) {
        result.reason = "Đang thu đủ cửa sổ lịch sử";
        return result;
    }

    if (window.back().mode == ModeStopped) {
        result.reason = "Xe đang dừng";
        return result;
    }

    double sensorChanges = 0.0;
    double pidReversals  = 0.0;
    double pidSum        = 0.0;
    double pidSqSum      = 0.0;
    double pidDeltaSum   = 0.0;
    double pwmDiffSum    = 0.0;
    double searchSeconds = 0.0;
    double lossEntries   = 0.0;
    double pidAbsSum     = 0.0;
    double baseSum       = 0.0;

    int lastDirection = 0; // -1 = lệch âm, +1 = lệch dương (ngoài vùng deadband)

    for (size_t i = 0; i < window.size(); ++i) {
        const Sample& cur = window[i];
        const double pid  = cur.output;

        // Kiểm tra đảo chiều điều khiển PID ngoài vùng chết (deadband)
        int direction = 0;
        if (pid > cfg.deadband) {
            direction = 1;
        } else if (pid < -cfg.deadband) {
            direction = -1;
        }

        if (direction != 0) {
            if (lastDirection != 0 && direction != lastDirection) {
                pidReversals += 1.0;
            }
            lastDirection = direction;
        }

        pidSum     += pid;
        pidSqSum   += pid * pid;
        pwmDiffSum += std::abs(cur.pwmL - cur.pwmR);
        pidAbsSum  += std::abs(pid);
        baseSum    += cur.base;

        // So sánh với mẫu liền trước để tính biến thiên và thời gian mất line
        if (i > 0) {
            const Sample& prev = window[i - 1];
            const int64_t dtMs = cur.t - prev.t;

            if (dtMs <= 0 || dtMs > cfg.maxGapMs) {
                result.reason = "Cửa sổ có khoảng trống dữ liệu";
                return result;
            }

            sensorChanges += (cur.left != prev.left) + (cur.right != prev.right);
            pidDeltaSum   += std::abs(pid - prev.output);

            if (prev.mode == ModeSearching) {
                searchSeconds += static_cast<double>(dtMs) / MilliScale;
            }

            const uint32_t newLosses = cur.losses - prev.losses;
            if (newLosses < HalfUint32Range) {
                lossEntries += newLosses;
            }
        }
    }

    const double sampleCount = static_cast<double>(window.size());
    const double spanSeconds = static_cast<double>(durationMs) / MilliScale;
    const double pidMean     = pidSum / sampleCount;
    const double pidVariance = std::max(0.0, (pidSqSum / sampleCount) - (pidMean * pidMean));

    result.x[SensorChangesPerSec] = sensorChanges / spanSeconds;
    result.x[ReversalsPerSec]     = pidReversals / spanSeconds;
    result.x[PidStd]              = std::sqrt(pidVariance);
    result.x[PidDeltaMean]        = pidDeltaSum / (sampleCount - 1.0);
    result.x[PwmDiffMean]         = pwmDiffSum / sampleCount;
    result.x[SearchFraction]      = searchSeconds / spanSeconds;
    result.x[SearchEntriesPerSec] = lossEntries / spanSeconds;
    result.x[PidAbsMean]          = pidAbsSum / sampleCount;
    result.x[BaseMean]            = baseSum / sampleCount;

    result.valid = true;
    return result;
}

// ============================================================================
// 5. Đánh giá trạng thái bằng Bộ luật (Rules) & Cây quyết định (Decision Tree)
// ============================================================================

Prediction rules(const Features& features) {
    if (!features.valid) {
        return {State::Unknown, features.reason};
    }

    const auto& x = features.x;

    // Luật 1: Đã xuất hiện hành vi tìm lại line trong cửa sổ 3 giây
    if (x[SearchFraction] > 0.05 || x[SearchEntriesPerSec] > 0.0) {
        return {
            State::Risk,
            "Đã có tìm lại line trong cửa sổ; đây không phải bằng chứng cảnh báo trước"
        };
    }

    // Luật 2: PID phải gồng lớn kèm lệch tốc độ hai bánh kéo dài
    if (x[PidAbsMean] > 100.0 && x[PwmDiffMean] > 100.0) {
        return {
            State::Risk,
            "Hiệu chỉnh lớn và chênh PWM kéo dài; cần kiểm tra thực tế"
        };
    }

    // Luật 3: Đảo chiều liên tục kèm biên độ PID và lệch PWM cao -> Dao động
    if (x[ReversalsPerSec] > 1.5 && x[PidStd] > 30.0 && x[PwmDiffMean] > 35.0) {
        return {
            State::Oscillating,
            "Hiệu chỉnh đổi chiều nhiều, biến thiên PID và chênh PWM cùng tăng; đường uốn cũng có thể gây dấu hiệu này"
        };
    }

    return {
        State::Stable,
        "Chưa vượt ngưỡng bộ quy tắc; chưa xác nhận chất lượng bám line thực tế"
    };
}

bool Tree::validate(std::string& error) const {
    const bool validNodeCount = !nodes.empty() && nodes.size() <= MaxTreeNodes;
    const bool validConfig    =
        (config.windowMs >= 2000 && config.windowMs <= 10000) &&
        (config.deadband >= 0.0  && config.deadband <= 100.0) &&
        (config.maxGapMs == 600);

    if (!validNodeCount || !validConfig) {
        error = "Invalid model size/config";
        return false;
    }

    std::vector<uint8_t> visited(nodes.size(), 0);
    const bool validStructure = validateTreeNode(nodes, 0, 0, visited);
    const bool allReachable   = std::find(visited.begin(), visited.end(), 0) == visited.end();

    if (!validStructure || !allReachable) {
        error = "Invalid/cyclic/unreachable tree";
        return false;
    }

    return true;
}

State Tree::predict(const Features& features) const {
    if (!features.valid || nodes.empty()) {
        return State::Unknown;
    }

    int nodeIndex = 0;
    for (int step = 0; step <= MaxTreeDepth; ++step) {
        if (nodeIndex < 0 || nodeIndex >= static_cast<int>(nodes.size())) {
            return State::Unknown;
        }

        const Node& node = nodes[nodeIndex];
        if (node.isLeaf()) {
            return static_cast<State>(node.label);
        }

        if (node.feature < 0 || node.feature >= FeatureCount) {
            return State::Unknown;
        }

        const double rawValue = features.x[node.feature];
        if (!std::isfinite(rawValue)) {
            return State::Unknown;
        }

        // scikit-learn ép đặc trưng về float32 trước khi so sánh với ngưỡng threshold
        const float valueF32 = static_cast<float>(rawValue);
        nodeIndex = (valueF32 <= node.threshold) ? node.left : node.right;
    }

    return State::Unknown;
}


// 6. Chính sách an toàn điều chỉnh tốc độ nền (Policy)


void Policy::reset() {
    last      = State::Unknown;
    streak    = 0;
    lastSent  = -100000;
    holdUntil = 0;
}

void Policy::observe(State state) {
    if (state == State::Unknown) {
        last   = State::Unknown;
        streak = 0;
    } else if (state == last) {
        streak = std::min(streak + 1, 100);
    } else {
        last   = state;
        streak = 1;
    }
}

void Policy::hold(int64_t now) {
    holdUntil = now + cfg.holdMs;
    streak    = 0;
}

int Policy::propose(int base, State state) const {
    const bool outOfBounds = (base < cfg.minimum || base > cfg.maximum);
    const bool noAction    = (state == State::Unknown || state == State::Stable);

    if (outOfBounds || noAction) {
        return base;
    }

    const int desiredDrop = (state == State::Risk) ? 10 : 5;
    const int actualDrop  = std::min(cfg.maxStep, desiredDrop);
    return std::max(cfg.minimum, base - actualDrop);
}

bool Policy::allowed(int64_t now, int base, int target, bool fresh, int mode, bool pending) const {
    const bool telemetryReady = fresh && (mode == ModeFollowing) && !pending;
    const bool confirmed      = (streak >= cfg.confirmations);
    const bool cooldownPassed = (now >= holdUntil) && (now - lastSent >= cfg.intervalMs);
    const bool validBase      = (base >= cfg.minimum && base <= cfg.maximum);
    const bool validTarget    = (target >= cfg.minimum && target <= cfg.maximum);
    const bool validStep      = (target < base) && (base - target <= cfg.maxStep);

    return telemetryReady && confirmed && cooldownPassed && validBase && validTarget && validStep;
}

} // namespace lf
