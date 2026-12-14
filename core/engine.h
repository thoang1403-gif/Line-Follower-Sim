#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace lf {

// ============================================================================
// 1. Định nghĩa đặc trưng (Features) & Trạng thái xe (Vehicle State)
// ============================================================================

constexpr int FeatureCount = 9;

// Chỉ số đặt tên rõ ràng thay vì dùng số ma thuật (x[0]..x[8])
enum FeatureIndex : int {
    SensorChangesPerSec = 0, // Số lần cảm biến đổi trạng thái / giây
    ReversalsPerSec     = 1, // Số lần PID đảo chiều vượt vùng chết / giây
    PidStd              = 2, // Độ lệch chuẩn đầu ra PID
    PidDeltaMean        = 3, // Trung bình độ biến thiên PID giữa 2 mẫu liên tiếp
    PwmDiffMean         = 4, // Trung bình chênh lệch xung |pwmL - pwmR|
    SearchFraction      = 5, // Tỷ lệ thời gian xe ở chế độ tìm lại line
    SearchEntriesPerSec = 6, // Số lần phát sinh mất line mới / giây
    PidAbsMean          = 7, // Trung bình độ lớn tuyệt đối |PID|
    BaseMean            = 8  // Tốc độ PWM nền trung bình
};

inline const std::array<const char*, FeatureCount> FeatureNames = {
    "sensor_changes_s",
    "reversals_s",
    "pid_std",
    "pid_delta_mean",
    "pwm_diff_mean",
    "search_fraction",
    "search_entries_s",
    "pid_abs_mean",
    "base_mean"
};

// Chế độ vận hành gửi từ vi điều khiển Arduino
enum VehicleMode : int {
    ModeStopped   = 0, // Xe đang dừng
    ModeFollowing = 1, // Xe đang bám line bình thường
    ModeSearching = 2  // Xe mất line, đang quay tìm lại vạch
};

// Nhãn phân loại tình trạng bám line
enum class State {
    Unknown     = -1,
    Stable      = 0, // Ổn định
    Oscillating = 1, // Dao động / lắc qua lại
    Risk        = 2  // Nguy cơ cao mất line
};

const char* stateKey(State state);

// ============================================================================
// 2. Cấu trúc gói tin & Giao thức truyền thông (Telemetry Protocol)
// ============================================================================

struct Sample {
    uint32_t boot     = 0; // Mã phiên khởi động của vi điều khiển
    uint32_t seq      = 0; // Số thứ tự gói tin
    uint32_t tick     = 0; // Mốc thời gian mili-giây trên mạch (có thể tràn vòng)
    uint32_t losses   = 0; // Tổng số lần mất line tích lũy
    uint32_t lastLoss = 0; // Thời điểm mất line gần nhất

    int64_t t        = 0;  // Trục thời gian liên tục (ms) đã chuẩn hóa trên PC
    int64_t received = 0;  // Thời điểm PC nhận được gói tin

    int left  = 0; // Cảm biến trái (0 hoặc 1)
    int right = 0; // Cảm biến phải (0 hoặc 1)
    int pwmL  = 0; // Xung PWM bánh trái (0..255)
    int pwmR  = 0; // Xung PWM bánh phải (0..255)
    int base  = 0; // Tốc độ PWM nền (0..255)
    int mode  = ModeStopped;

    bool synthetic = true; // true = dữ liệu mô phỏng, false = phần cứng thật

    double error  = 0.0;
    double output = 0.0;
    double kp     = 0.0;
    double ki     = 0.0;
    double kd     = 0.0;

    std::string wire; // Chuỗi bản tin gốc nhận trên đường truyền
};

// Gói phản hồi lệnh điều khiển: code 0=OK, 1=range, 2=state, 3=rate, 4=syntax
struct Ack {
    uint32_t id = 0;
    int code    = 0;
    int base    = 0;
    std::string op = "PWM";
};

uint16_t crc16(std::string_view data);
std::string frame(std::string_view body);
std::string encode(const Sample& sample);
std::string command(uint32_t id, const std::string& op, int value);
std::string commandPID(uint32_t id, double kp, double ki, double kd);

// Bộ giải mã luồng byte Serial/TCP thành các gói Sample và Ack
class Decoder {
    std::string buffer;
    bool discard = false;

public:
    uint64_t errors = 0;
    std::function<void(Sample)> sample;
    std::function<void(Ack)> ack;

    Decoder();
    void feed(std::string_view bytes);
    void reset();

private:
    void parseLine(std::string_view rawLine);
};

// ============================================================================
// 3. Khôi phục trục thời gian & Cửa sổ trích xuất đặc trưng (Window & Features)
// ============================================================================

// Đồng bộ đồng hồ và số thứ tự gói tin (xử lý tràn số uint32 và reset mạch)
class Timeline {
    bool initialized = false;
    Sample previous;

public:
    uint64_t missing = 0;

    void reset();
    // Kết quả: 1 = hợp lệ, 0 = trùng/sai thứ tự, 2 = sang phiên boot mới
    int accept(Sample& sample);
};

struct FeatureConfig {
    int windowMs    = 3000; // Độ rộng cửa sổ phân tích (ms)
    double deadband = 5.0;  // Ngưỡng bỏ qua dao động PID nhỏ
    int maxGapMs    = 600;  // Khoảng đứt quãng tối đa cho phép giữa 2 mẫu (ms)
};

struct Features {
    std::array<double, FeatureCount> x{};
    bool valid    = false;
    int64_t start = 0;
    int64_t end   = 0;
    std::string reason;
};

Features extract(const std::deque<Sample>& window, const FeatureConfig& cfg);

class Window {
    std::deque<Sample> data;

public:
    FeatureConfig cfg;

    void clear() { data.clear(); }
    void push(const Sample& sample);
    Features features() const { return extract(data, cfg); }
    const std::deque<Sample>& samples() const { return data; }
};

// ============================================================================
// 4. Phân loại trạng thái (Rule-based & Decision Tree) & Chính sách giảm tốc
// ============================================================================

struct Prediction {
    State state = State::Unknown;
    std::string reason;
};

Prediction rules(const Features& features);

struct Node {
    int feature      = -1; // -1 nếu là nút lá
    int left         = -1;
    int right        = -1;
    int label        = -1;
    double threshold = 0.0;

    bool isLeaf() const { return feature == -1; }
};

class Tree {
public:
    std::vector<Node> nodes;
    std::string id;
    bool realData = false;
    FeatureConfig config;

    bool validate(std::string& error) const;
    State predict(const Features& features) const;
};

struct PolicyConfig {
    int minimum       = 20;   // PWM tối thiểu cho phép
    int maximum       = 180;  // PWM tối đa cho phép
    int maxStep       = 10;   // Mức giảm PWM tối đa mỗi lần
    int intervalMs    = 3000; // Thời gian nghỉ tối thiểu giữa 2 lệnh (ms)
    int holdMs        = 5000; // Thời gian khóa tự động sau khi người dùng can thiệp (ms)
    int confirmations = 3;    // Số lần dự đoán xấu liên tiếp cần đạt trước khi giảm PWM
};

class Policy {
    State last       = State::Unknown;
    int streak       = 0;
    int64_t lastSent = -100000;
    int64_t holdUntil = 0;

public:
    PolicyConfig cfg;

    void reset();
    void observe(State state);
    void hold(int64_t now);
    int propose(int base, State state) const;
    bool allowed(int64_t now, int base, int target, bool fresh, int mode, bool pending) const;
    void sent(int64_t now) {
        lastSent = now;
        streak   = 0;
    }
};

} // namespace lf
