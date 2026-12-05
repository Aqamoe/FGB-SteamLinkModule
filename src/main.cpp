// Steam Link（Meta Quest 眼动/面捕）→ FaceGaze Bridge 原生模块。
//
// 监听本机 Steam Link 客户端转发的 OSC（UDP 9015），重组被 Valve 拆开的
// bundle，输出 Unified Expressions 表情、睁眼度与眼动追踪的注视方向。
// 不需要 VRCFT，不注入任何进程，也不需要管理员权限。

#include "steamlink_payload.hpp"

#include "fgb/kit/config.hpp"
#include "fgb/kit/module.hpp"

#include <cstdint>
#include <cstdio>
#include <string>

namespace {

constexpr std::uint16_t kDefaultPort = 9015;
constexpr std::uint64_t kNoDataTimeoutNs = 10ull * 1000ull * 1000ull * 1000ull;
constexpr std::uint64_t kWarnIntervalNs = 5ull * 1000ull * 1000ull * 1000ull;
// 眼动诊断日志的节拍。5 s 一条，一小时的 engine.log 多 720 行，诊断够用、不刷屏。
constexpr std::uint64_t kGazeDiagIntervalNs = 5ull * 1000ull * 1000ull * 1000ull;

// 日志里的浮点数：std::to_string 会给 6 位小数，坐标看不出重点还把长度翻倍。
std::string Fixed(float value, int decimals) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, static_cast<double>(value));
    return std::string{buffer};
}

constexpr float kRadToDeg = 57.29577951308232f;

// 眼动诊断：同一份眼动在 Valve 那边的三种编码并排打出来。只看注视点永远分不清
// 「头部局部」这个假设对不对，旁边摆上 Valve 自己算好的头像偏转量才有标尺。
//
// 拆成两条是有原因的：宿主给模块日志的缓冲区只有 FGB_HOST_SHM_LOG_TEXT = 192 字节，
// 而中文一个字 3 字节——一条长日志会被截断在半个汉字上。两条都用 ASCII 写数值，
// 各自控制在 150 字节以内。
std::string GazeDiagPoint(const steamlink::FrameState& state, std::size_t published,
                          std::size_t frames) {
    std::string line = "[gaze] " + std::to_string(published) + "/" + std::to_string(frames);
    if (!state.gaze_valid) {
        line += " no /sl/eyeTrackedGazePoint";
        return line;
    }
    const float x   = state.gaze_point[0];
    const float y   = state.gaze_point[1];
    const float z   = state.gaze_point[2];
    const float len = std::sqrt(x * x + y * y + z * z);
    if (!(len > 1e-6f)) {
        line += " zero vector";
        return line;
    }
    const float nx = x / len;
    const float ny = y / len;
    const float nz = z / len;
    const float ny_clamped = ny > 1.0f ? 1.0f : (ny < -1.0f ? -1.0f : ny);
    // 俯仰与 z 的朝向无关；偏航差一个 180° 翻面，所以两种朝向都写出来
    const float yaw_minus_z = std::atan2(nx, -nz) * kRadToDeg;
    const float yaw_plus_z  = std::atan2(nx, nz) * kRadToDeg;
    const float pitch       = std::asin(ny_clamped) * kRadToDeg;
    return line + " p=(" + Fixed(x, 3) + "," + Fixed(y, 3) + "," + Fixed(z, 3) + ") |p|=" +
           Fixed(len, 3) + " -Z:yaw=" + Fixed(yaw_minus_z, 1) + ",pitch=" + Fixed(pitch, 1) +
           " +Z:yaw=" + Fixed(yaw_plus_z, 1);
}

// 对照组：CenterVecFull 与头像参数。点积≈1 说明注视点和 CenterVecFull 是同一条射线
// （坐标系一致）；差得远说明注视点不是头部局部的东西。头像参数若平滑而注视点算出的
// 角度常年 >30°，答案就是「原点不在头部」。
std::string GazeDiagAlt(const steamlink::FrameState& state) {
    constexpr const char* kNames[4] = {"LX", "LY", "RX", "RY"};
    std::string line = "[gaze] alt";
    if (state.center_vec_args > 0) {
        const float cx  = state.center_vec[0];
        const float cy  = state.center_vec[1];
        const float cz  = state.center_vec[2];
        const float x   = state.gaze_point[0];
        const float y   = state.gaze_point[1];
        const float z   = state.gaze_point[2];
        const float len = std::sqrt(x * x + y * y + z * z);
        const float dot = len > 1e-6f ? (x * cx + y * cy + z * cz) / len : 0.0f;
        line += " cv" + std::to_string(state.center_vec_args) + "=(" + Fixed(cx, 3) + "," +
                Fixed(cy, 3) + "," + Fixed(cz, 3) + ") dot=" + Fixed(dot, 3);
    }
    for (int i = 0; i < 4; ++i) {
        if (state.eye_param_valid[i]) {
            line += std::string{" "} + kNames[i] + "=" + Fixed(state.eye_param[i], 3);
        }
    }
    return line;
}

class SteamLinkSource : public fgb::kit::IModuleSource {
public:
    bool Start(fgb::kit::Host& host, const FgbInitParams& params, std::string& error) override {
        fgb::kit::ConfigIni config;
        std::string config_error;
        const std::string directory = params.module_dir != nullptr ? params.module_dir : "";
        bool config_loaded = false;
        // config.ini 是可选项：宿主目录若含 UTF-8 非 ASCII 路径，ConfigIni 内部的
        // 文件系统转换在系统代码页不认时可能抛异常——不能因此砸掉整个模块。
        try {
            config_loaded = config.Load(directory, "config.ini", config_error);
        } catch (const std::exception& e) {
            host.Warn(std::string{"读取 config.ini 异常（路径编码不被系统代码页接受？）："} +
                      e.what());
        }
        if (config_loaded) {
            port_ = static_cast<std::uint16_t>(config.GetInt("port", port_));
            gaze_diag_enabled_ = config.GetInt("gaze_diag", 0) != 0;
            if (!config_error.empty()) {
                host.Warn("config.ini：" + config_error);
            }
            if (!config.UnknownKeys().empty()) {
                host.Warn("config.ini 有未识别的键：" + config.UnknownKeys()[0]);
            }
        }

        fgb::kit::ShapeTable table;
        steamlink::DeclareTargets(table);
        if (!table.Build(host)) {
            error = "宿主没有提供 shape_index，无法映射 Unified Expressions";
            return false;
        }
        if (table.ResolvedCount() < table.Size()) {
            host.Warn("部分 Unified Expressions 形状未被宿主识别，已跳过 " +
                      std::to_string(table.Size() - table.ResolvedCount()) + " 个");
        }
        table_ = std::move(table);

        if (!endpoint_.Bind(port_, error)) {
            return false;
        }
        host.Info("Steam Link 监听 UDP " + std::to_string(port_) +
                  "，等待本机 Steam Link 客户端转发眼动/面捕数据");
        host.StatusStarting("等待 Steam Link 数据");
        return true;
    }

    bool Read(fgb::kit::Host& host, FgbFrameSlot& slot, std::uint64_t now_ns) override {
        bool merged = false;

        fgb::kit::UdpPacket datagram;
        // bundle 会被 Valve 拆到多个数据报里，必须按到达顺序全部合并，
        // 不能像低频来源那样只取最新一包。
        while (endpoint_.Poll(datagram)) {
            const std::string_view text{reinterpret_cast<const char*>(datagram.data.data()),
                                        datagram.data.size()};
            std::string error;
            if (steamlink::MergeDatagram(text, state_, stats_, now_ns, error)) {
                merged = true;
            } else {
                host.WarnThrottled(warn_ns_, now_ns, kWarnIntervalNs, "丢弃一包 OSC：" + error);
            }
        }

        if (stats_.unknown != reported_unknown_ &&
            (unknown_warn_ns_ == 0 || now_ns - unknown_warn_ns_ >= kWarnIntervalNs)) {
            unknown_warn_ns_ = now_ns;
            reported_unknown_ = stats_.unknown;
            host.Warn("Steam Link 累计忽略 " + std::to_string(stats_.unknown) +
                      " 条无法识别的 OSC 消息，首个地址：" + stats_.first_unknown);
        }
        if (stats_.malformed != reported_malformed_ &&
            (malformed_warn_ns_ == 0 || now_ns - malformed_warn_ns_ >= kWarnIntervalNs)) {
            malformed_warn_ns_ = now_ns;
            reported_malformed_ = stats_.malformed;
            host.Warn("Steam Link 累计 " + std::to_string(stats_.malformed) +
                      " 条消息参数缺失或类型不对，相关数据按无效处理");
        }

        // 注视方向被判为不可信：把原始注视点写进日志。用户看到的症状是「眼动输出
        // 只有在 0 和 1 之间跳、没有中间值」，原因就藏在这三个数字里——原点是否在
        // 头部、+Z 还是 -Z 朝前，一看便知。
        if (stats_.gaze_rejected != reported_gaze_rejected_ &&
            (gaze_reject_warn_ns_ == 0 || now_ns - gaze_reject_warn_ns_ >= kWarnIntervalNs)) {
            gaze_reject_warn_ns_    = now_ns;
            reported_gaze_rejected_ = stats_.gaze_rejected;
            host.Warn("Steam Link 注视方向超出人眼范围，已丢弃 " +
                      std::to_string(stats_.gaze_rejected) + " 帧：原始注视点 (" +
                      Fixed(stats_.reject_point[0], 3) + ", " +
                      Fixed(stats_.reject_point[1], 3) + ", " +
                      Fixed(stats_.reject_point[2], 3) + ")，按「头部局部、-Z 向前」算得 yaw=" +
                      Fixed(stats_.reject_yaw_deg, 1) + "° pitch=" +
                      Fixed(stats_.reject_pitch_deg, 1) +
                      "°。若长期如此，说明 /sl/eyeTrackedGazePoint 的坐标系与本模块假设不符");
        }

        // 眼动诊断：把同一份眼动的三种编码并排打出来（config.ini 的 gaze_diag = 1 才开）。
        // 坐标系的疑问在 2026-12-05 已经用这几行查清了——注视点是单位向量、-Z 朝前，
        // 与 Valve 自己的 LeftEyeX/Y 严格成比例，模块侧没错。留着是为了下次协议变化时
        // 不必再发一版诊断版，但默认关掉：2 行 / 5 s 对正常用户只是噪声。
        if (gaze_diag_enabled_ && now_ns - gaze_diag_ns_ >= kGazeDiagIntervalNs) {
            gaze_diag_ns_ = now_ns;
            const std::size_t published = stats_.gaze_published - reported_gaze_published_;
            const std::size_t frames    = stats_.frames - reported_frames_;
            reported_gaze_published_    = stats_.gaze_published;
            reported_frames_            = stats_.frames;
            host.Info(GazeDiagPoint(state_, published, frames));
            host.Info(GazeDiagAlt(state_));
        }

        // 收包线程的时间戳可能比本帧 now_ns 晚几微秒（同一 steady_clock 的
        // 线程竞态），取较大值，避免 Kit 里 (now - last) 的无符号下溢。
        const std::uint64_t last_packet_ns = endpoint_.LastPacketNs();
        const std::uint64_t sample_ns = last_packet_ns > now_ns ? last_packet_ns : now_ns;
        if (!staleness_.Check(host, last_packet_ns, sample_ns) || !merged) {
            return false;
        }

        steamlink::WriteFrame(state_, table_, &slot, now_ns, stats_);
        return true;
    }

    void Stop(fgb::kit::Host& host) override {
        endpoint_.Close();
        host.StatusStopped("Steam Link 已停止");
    }

private:
    fgb::kit::UdpEndpoint endpoint_;
    fgb::kit::ShapeTable table_;
    steamlink::FrameState state_;
    steamlink::Stats stats_;
    fgb::kit::Staleness staleness_{kNoDataTimeoutNs, "Steam Link"};
    std::uint16_t port_ = kDefaultPort;
    std::uint64_t warn_ns_ = 0;
    std::uint64_t unknown_warn_ns_ = 0;
    std::uint64_t malformed_warn_ns_ = 0;
    std::uint64_t gaze_reject_warn_ns_ = 0;
    std::size_t reported_unknown_ = 0;
    std::size_t reported_malformed_ = 0;
    std::size_t reported_gaze_rejected_ = 0;
    bool gaze_diag_enabled_ = false;
    std::uint64_t gaze_diag_ns_ = 0;
    std::size_t reported_gaze_published_ = 0;
    std::size_t reported_frames_ = 0;
};

} // namespace

FGB_KIT_EXPORT(SteamLinkSource, "com.fgbbridge.steamlink", "Steam Link",
               FGB_CAP_EXPRESSION | FGB_CAP_EYES | FGB_CAP_GAZE)
