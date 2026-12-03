/**
 * @file android_watch_jni.cpp
 * @brief Android ARM64 Vulkan 3D Watch 渲染引擎 JNI 桥接与交互主入口 (libendfield_watch.so)
 *
 * 架构与职责说明：
 * 1. JNI 生命周期管理：对应 Java 类 com.y700.hudlock.poc.NativeWatchBridge，
 *    负责 ANativeWindow 绑定、VkAndroidHost 初始化、分辨率变更重建交换链与安全销毁。
 * 2. 动态贴图热更新槽位 (CustomTextureEntry)：
 *    将 Android Canvas 绘制的 HiDPI RGBA 纹理实时注入上游 Watch 3D 场景树节点：
 *    - 中央表盘 (desktop.center.clock)：时钟 / 课表 / 电量盘 / 设置 / 歌词音浪 / 双页混音台 / 亮度台
 *    - 左侧功能柱槽位 #2–#4 (desktop.lbtn.1 ~ desktop.lbtn.3)：音量 / 亮度 / 手电筒
 *    - 右侧 10 键功能阵 (desktop.rbtn.0 ~ desktop.rbtn.9)：系统快捷开关与应用直达
 *    - 顶部弧形栏 (desktop.top.icon.* / desktop.top.weather / desktop.top.battery)
 *    - 右上通知公告栏 (desktop.banner.*) 与左下多媒体卡片 (desktop.profile.*)
 * 3. 3D 物理交互与视差相机：
 *    结合上游 SourceCamera / ButtonAnimation / SelectableColor 实现：
 *    - 陀螺仪 + 手指拖拽 3D 视差俯仰/横滚相机驱动
 *    - 3D 射线点击命中测试 (Raycast Hit-Testing) 与按钮按压弹簧阻尼 (TactileSpring)
 *    - 右侧菜单列表惯性阻尼滚动 (nativeOnRightListScroll)
 *
 * 开源依赖来源：
 * - 上游 Watch 核心引擎：https://github.com/DDDuoDuo/EndfieldHUD (MIT License)
 * - 详见仓库根目录 README.md 与 THIRD-PARTY-NOTICES.md
 */
#include "vk_source_graphics.hpp"
#include "watch_material_presentation.hpp"
#include "native/source_graphics.hpp"
#include "native/source_scene.hpp"
#include "core/motion.hpp"
#include "core/source_animation.hpp"
#include "core/source_button_motion.hpp"
#include "core/source_camera.hpp"
#include "core/source_selectable_color.hpp"
#include "core/source_watch_frame.hpp"
#include "core/source_watch_layout.hpp"
#include "core/watch_runtime_input.hpp"
#include "core/data/data_store.hpp"

#include <android/log.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace ehud::data {
std::string makeUUID() {
    std::random_device rd;
    std::mt19937_64 gen(rd());
    std::uniform_int_distribution<uint64_t> dis;
    uint64_t a = dis(gen);
    uint64_t b = dis(gen);
    a = (a & 0xffffffffffff0fffULL) | 0x0000000000004000ULL;
    b = (b & 0x3fffffffffffffffULL) | 0x8000000000000000ULL;
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%08x-%04x-%04x-%04x-%012llx",
        static_cast<unsigned>((a >> 32) & 0xffffffffULL),
        static_cast<unsigned>((a >> 16) & 0xffffULL),
        static_cast<unsigned>(a & 0xffffULL),
        static_cast<unsigned>((b >> 48) & 0xffffULL),
        static_cast<unsigned long long>(b & 0xffffffffffffULL));
    return std::string(buf);
}
} // namespace ehud::data

#define JLOGI(...) __android_log_print(ANDROID_LOG_INFO, "Y700_VK_WATCH", __VA_ARGS__)
#define JLOGE(...) __android_log_print(ANDROID_LOG_ERROR, "Y700_VK_WATCH", __VA_ARGS__)

namespace {
using namespace endfield::android_vk;
using namespace endfield::native;
using namespace endfield::core;
using namespace endfield::core::source;

struct CustomTextureEntry {
    unsigned width{0}, height{0};
    std::vector<std::uint8_t> rgba;
    std::uint64_t revision{1};
};

struct TactileSpring {
    std::string nodeID;
    bool held{false};
    double downTime{0.0};
    double upTime{-1.0};
};

struct WatchEngineState {
    ANativeWindow* window{nullptr};
    std::unique_ptr<VkAndroidHost> host;
    std::unique_ptr<SourceGraphics> gpu;
    std::unique_ptr<SourceScene> scene;
    std::unique_ptr<WatchRuntimeInput> runtimeInput;
    std::unique_ptr<WatchAnimation> watchAnim;
    std::unique_ptr<DesktopAmbientMotion> ambient;
    std::unique_ptr<DesktopNavigationLayout> navLayout;
    std::unique_ptr<ButtonAnimation> buttonAnim;
    std::unique_ptr<SelectableColor> selectableColor;
    std::unique_ptr<DesktopHoverFeedback> hoverFeedback;
    std::unique_ptr<SourceWatchFrameBuilder> frameBuilder;
    std::unique_ptr<WatchMaterialPresentation> presentation;
    SourceFrameParameters baseParams;

    // Key scene node IDs
    std::string contentNodeID;
    std::string bannerNodeID;
    std::string bannerBgNodeID;
    std::string rightTechlineYellowID;
    std::string leftTechlineYellowID;
    std::string leftTechline0ID;
    std::vector<std::string> leftWhiteTechlineIDs;
    std::string leftColNodeID;
    std::string rightScrollNodeID;
    std::string rightDecoLineNodeID;
    std::string hudBgShdowNodeID;
    std::string triagleNodeID;
    std::string centerClockNodeID;
    std::string playInfoPosNodeID;
    std::string quitBtnNodeID;
    std::string leftUnlockIconNodeID;
    std::string leftVolumeIconNodeID;
    std::string leftBrightnessIconNodeID;
    std::string leftTorchIconNodeID;
    std::string topLeftRootNodeID;
    std::string topLeftBtnGearID;
    std::string topLeftBtnMailID;
    std::string topLeftBtnAlertID;
    std::string topWeatherRootNodeID;
    std::string topWeatherNodeID;
    std::string topBatteryCellNodeID;
    std::string topBatteryNodeID;
    std::vector<std::string> topLeftIconNodeIDs;
    std::vector<std::string> recenterRingNodeIDs;
    std::array<std::string, 6> whiteRingArcNodeIDs;
    std::vector<std::string> rightBtnIconNodeIDs;

    // Authentic Endfield button animation & touch raycast state
    std::set<std::string, std::less<>> animatorRootSet;
    std::set<std::string, std::less<>> selectableButtonSet;
    std::set<std::string, std::less<>> rowPoolButtonSet;
    std::string pressedRawButtonID;
    std::string pressedAnimRootID;
    std::string pressedSelectableID;
    std::string pulseAnimRootID;
    std::string pulseSelectableID;
    double pulseUntilTime{-1.0};
    std::vector<TactileSpring> springs;
    DesktopScrollMotion scrollMotion;
    double rScrollPos{1.0};
    double rScrollTarget{1.0};
    double rScrollVel{0.0};
    bool rScrollDragging{false};
    double rScrollLastTime{-1.0};

    // Latest camera/frame state for exact 3D button raycasting
    Matrix4 lastVP;
    uint32_t lastW{0}, lastH{0};
    const SourceWatchFrame* lastFrame{nullptr};
    double lastTimeSeconds{0.0};

    std::map<std::string, CustomTextureEntry> customTextures;
    std::uint64_t lastStructuralCommit{0};
    bool gpuUploaded{false};
    std::mutex mu;
    bool ready{false};
};

WatchEngineState gEngine;

std::string jstrToStd(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string out(c ? c : "");
    if (c) env->ReleaseStringUTFChars(s, c);
    return out;
}

std::string resolveAncestorInSet(const std::string& startID, const std::set<std::string, std::less<>>& set) {
    if (!gEngine.runtimeInput || startID.empty()) return {};
    const auto& scene = gEngine.runtimeInput->scene();
    std::optional<std::string> cur = startID;
    int hops = 0;
    while (cur && hops++ < 8) {
        if (set.contains(*cur)) return *cur;
        const auto* n = scene.node(*cur);
        if (!n) break;
        cur = n->parent;
    }
    return {};
}

std::string resolveSpringNodeForHit(const std::string& hitID) {
    if (!gEngine.runtimeInput || hitID.empty()) return {};
    const auto* n = gEngine.runtimeInput->scene().node(hitID);
    if (!n) return {};
    if (n->path.find("QuitBtn") != std::string::npos) return gEngine.quitBtnNodeID;
    if (n->path.find("PlayInfo") != std::string::npos) return gEngine.playInfoPosNodeID;
    if (n->path.find("BannerNode") != std::string::npos) return gEngine.bannerNodeID;
    if (n->path.find("MoneyCell") != std::string::npos) return gEngine.topBatteryCellNodeID;
    if (n->path.find("TopLeftBtn2") != std::string::npos) return gEngine.topWeatherRootNodeID;
    const auto animRoot = resolveAncestorInSet(hitID, gEngine.animatorRootSet);
    if (!animRoot.empty()) return animRoot;
    return hitID;
}

void triggerSpringDown(const std::string& nodeID, double t) {
    if (nodeID.empty()) return;
    for (auto& s : gEngine.springs) {
        if (s.nodeID == nodeID) {
            s.held = true;
            s.downTime = t;
            s.upTime = -1.0;
            return;
        }
    }
    gEngine.springs.push_back(TactileSpring{nodeID, true, t, -1.0});
}

void triggerSpringUp(const std::string& nodeID, double t) {
    for (auto& s : gEngine.springs) {
        if (s.nodeID == nodeID && s.held) {
            s.held = false;
            s.upTime = t;
        }
    }
}

void releaseAllHeldSprings(double t) {
    for (auto& s : gEngine.springs) {
        if (s.held) {
            s.held = false;
            s.upTime = t;
        }
    }
}

double computeSpringScaleMultiplier(const TactileSpring& s, double t) {
    if (s.held) {
        const double dt = std::max(0.0, t - s.downTime);
        const double k = 1.0 - std::exp(-dt * 28.0);
        return 1.0 - 0.065 * k; // Smooth crisp tactile depress to 0.935x
    }
    if (s.upTime >= 0.0) {
        const double dt = std::max(0.0, t - s.upTime);
        if (dt > 0.38) return 1.0;
        // Damped spring overshoot rebound (0.935 -> 1.028 -> 1.000)
        return 1.0 - 0.065 * std::exp(-dt * 14.0) * std::cos(dt * 22.0);
    }
    return 1.0;
}

void clearPulseIfExpired(double t) {
    if (gEngine.pulseUntilTime >= 0.0 && t >= gEngine.pulseUntilTime) {
        if (!gEngine.pulseAnimRootID.empty() && gEngine.pulseAnimRootID != gEngine.pressedAnimRootID && gEngine.buttonAnim) {
            gEngine.buttonAnim->setHovered(false, gEngine.pulseAnimRootID, t);
            gEngine.buttonAnim->setState(ButtonState::normal, gEngine.pulseAnimRootID, t);
        }
        if (!gEngine.pulseSelectableID.empty() && gEngine.pulseSelectableID != gEngine.pressedSelectableID && gEngine.selectableColor) {
            gEngine.selectableColor->setState(SelectableState::normal, gEngine.pulseSelectableID, t);
        }
        if (gEngine.frameBuilder && gEngine.pressedRawButtonID.empty()) {
            gEngine.frameBuilder->setDesktopRaisedButton(std::nullopt);
        }
        gEngine.pulseAnimRootID.clear();
        gEngine.pulseSelectableID.clear();
        gEngine.pulseUntilTime = -1.0;
    }
}

void buildCameraAndFrame(uint32_t w, uint32_t h, float timeSeconds, float pitchDeg, float rollDeg, bool allowUpload) {
    const double tNow = static_cast<double>(timeSeconds);
    gEngine.lastTimeSeconds = tNow;
    clearPulseIfExpired(tNow);

    const auto& cam = gEngine.runtimeInput->camera();
    const Vec2 screen{static_cast<double>(w), static_cast<double>(h)};
    const auto lay = cam.layout(screen);

    // Pure upstream GitHub DDDuoDuo/EndfieldHUD 3D pitch (+22.02 deg preserved 100% intact for rings/triangles/ribbons!)
    // + pure rigid-body in-plane Z-roll leveling (-2.805 deg) that zeros WatchPanel_PC/Content's authored +2.80 deg CCW skew
    // with ZERO 3D parallax distortion!
    const double pd = static_cast<double>(pitchDeg);
    const double rd = static_cast<double>(rollDeg);
    const double p = (pd < 0.0)
            ? (26.0 * std::tanh(pd / 36.0))
            : (14.0 * std::tanh(pd / 24.0));
    const double y = 18.0 * std::tanh(-rd / 28.0);
    const auto levelRoll = SourceCamera::eulerQuaternion({0.0, 0.0, -2.65});
    const auto gyroRot = SourceCamera::eulerQuaternion({p, y, 0.0});
    const auto rot = multiplyQuaternion(cam.rootRotation(), multiplyQuaternion(gyroRot, levelRoll));
    // Exact upstream GitHub desktopFrame scaled to fill 3040x1904 (~92% W / ~87% H), dead-centered X (1520), lifted ~0.8cm up!
    auto cf = cam.desktopFrame(screen, rot, Vec2{-0.012, 0.022}, 1.22);

    // Cache unflipped Y-up VP matrix matching SourceWatchFrame::buttonAt() convention
    gEngine.lastVP = cf.projection * cf.view;
    gEngine.lastW = w;
    gEngine.lastH = h;

    SourceFrameParameters params = gEngine.baseParams;
    params.timeSeconds = timeSeconds;
    params.width = w;
    params.height = h;
    params.camera = cam.gpu(cf);

    // Evaluate REAL EndfieldHUD.exe settled open pose + exact upstream GitHub DesktopAmbientMotion
    // (independent organic MiddleDecoNode ring speeds + 6 independently spinning 3D triangle_fx1 yellow triangles!)
    const double entranceEnd = gEngine.watchAnim->entrance().lastKeyTime;
    Pose pose = gEngine.watchAnim->pose(entranceEnd, std::nullopt, std::nullopt, lay.canvasSize);
    if (gEngine.ambient) {
        gEngine.ambient->apply(tNow, pose);
    }

    // Apply ALL 32 authentic Endfield Unity button Animator clips (Pressed / Highlighted / Normal + HoverHint)!
    if (gEngine.buttonAnim) {
        gEngine.buttonAnim->apply(pose, tNow);
    }

    // 100% pure upstream GitHub DDDuoDuo/EndfieldHUD WatchPanel_PC/Content, rings, triangles, ribbons,
    // Left 4-tile column, Right 10-tile column, BannerNode, and bottom yellow plates — ZERO conflicting overrides!
    // Exact inverse of (levelRoll * WatchPanel_PC/Content) so BannerNode & Battery capsule stand 100% flat & upright (0 deg tilt)
    static constexpr Quaternion kFlatUprightRot{-0.190992, 0.000848, -0.001333, 0.981590};
    if (!gEngine.bannerNodeID.empty()) {
        // Slimmed-down & vertically fuller (1:1 pixel ratio) flat upright Notice Banner clear of YellowRing/triangle & right margin
        if (const auto* bn = gEngine.runtimeInput->scene().node(gEngine.bannerNodeID)) {
            auto& bt = pose.transforms[gEngine.bannerNodeID];
            bt.localRotation = kFlatUprightRot;
            bt.localScale = Vec3{1.12, 1.12, 1.0};
            if (bt.localPosition.has_value()) {
                (*bt.localPosition)[0] += 42.0;
                (*bt.localPosition)[1] -= 12.0;
            } else {
                Vec3 baseAnc = bt.anchoredPosition3D.value_or(
                    Vec3{bn->rect ? bn->rect->anchoredPosition[0] : bn->position[0],
                         bn->rect ? bn->rect->anchoredPosition[1] : bn->position[1],
                         bn->position[2]});
                if (bt.positionComponents.count(0)) {
                    bt.positionComponents[0] += 42.0;
                } else {
                    baseAnc[0] += 42.0;
                }
                if (bt.positionComponents.count(1)) {
                    bt.positionComponents[1] -= 12.0;
                } else {
                    baseAnc[1] -= 12.0;
                }
                bt.anchoredPosition3D = baseAnc;
            }
        }
    }
    if (!gEngine.bannerBgNodeID.empty()) {
        pose.transforms[gEngine.bannerBgNodeID].localRotation = Quaternion{0.0, 0.0, 0.0, 1.0};
    }
    if (!gEngine.centerClockNodeID.empty()) {
        // Holographic digital clock centered optically inside the authentic upstream Watch dial
        auto& ck = pose.transforms[gEngine.centerClockNodeID];
        ck.active = true;
        ck.localRotation = Quaternion{0.0, 0.0, 0.0, 1.0};
        ck.anchoredPosition3D = Vec3{0.0, -64.0, -40.0};
        ck.localScale = Vec3{1.0, 1.0, 1.0};
        auto& cp = pose.properties[gEngine.centerClockNodeID];
        cp["m_Color.r"] = 1.0;
        cp["m_Color.g"] = 1.0;
        cp["m_Color.b"] = 1.0;
        cp["m_Color.a"] = 1.0;
    }
    if (!gEngine.playInfoPosNodeID.empty()) {
        // Bottom-left NetEase Music Player at authentic upstream PlayInfoPosNode slot (1.08x crisp & non-overlapping)
        auto& pi = pose.transforms[gEngine.playInfoPosNodeID];
        pi.localScale = Vec3{1.08, 1.08, 1.0};
        pi.anchoredPosition3D = Vec3{-22.0, -406.0, 0.0};
    }
    if (!gEngine.quitBtnNodeID.empty()) {
        // Unobstructed red power button cleanly to the left of Music Player (authentic QuitBtn slot)
        auto& qb = pose.transforms[gEngine.quitBtnNodeID];
        qb.localScale = Vec3{0.44, 0.44, 1.0};
        qb.anchoredPosition3D = Vec3{-288.0, -396.0, 0.0};
    }
    if (!gEngine.leftUnlockIconNodeID.empty()) {
        // Left 4-tile column Slot #1 (CharInfoBtn): exact GitHub EndfieldHUD caption/icon plane alignment
        auto& lu = pose.transforms[gEngine.leftUnlockIconNodeID];
        lu.active = true;
        lu.localPosition.reset();
        lu.positionComponents.clear();
        lu.anchoredPosition3D = Vec3{-10.0, 0.0, 0.0};
        lu.localScale = Vec3{1.0, 1.0, 1.0};
        auto& lup = pose.properties[gEngine.leftUnlockIconNodeID];
        lup["m_Color.r"] = 1.0;
        lup["m_Color.g"] = 1.0;
        lup["m_Color.b"] = 1.0;
        lup["m_Color.a"] = 1.0;
    }
    if (!gEngine.leftVolumeIconNodeID.empty()) {
        // Left 4-tile column Slot #2 (ActivityBtn, 268x188 keycap): Multi-Channel Audio Mixer plane
        auto& lv = pose.transforms[gEngine.leftVolumeIconNodeID];
        lv.active = true;
        lv.localPosition.reset();
        lv.positionComponents.clear();
        lv.anchoredPosition3D = Vec3{-5.0, 0.0, 0.0};
        lv.localScale = Vec3{1.0, 1.0, 1.0};
        auto& lvp = pose.properties[gEngine.leftVolumeIconNodeID];
        lvp["m_Color.r"] = 1.0;
        lvp["m_Color.g"] = 1.0;
        lvp["m_Color.b"] = 1.0;
        lvp["m_Color.a"] = 1.0;
    }
    if (!gEngine.leftBrightnessIconNodeID.empty()) {
        // Left 4-tile column Slot #3 (GachaBtn/Icon01, 274x192 keycap): Brightness & Eye-Care Console plane
        auto& lb = pose.transforms[gEngine.leftBrightnessIconNodeID];
        lb.active = true;
        lb.localPosition.reset();
        lb.positionComponents.clear();
        lb.anchoredPosition3D = Vec3{-3.0, 0.0, 0.0};
        lb.localScale = Vec3{1.0, 1.0, 1.0};
        auto& lbp = pose.properties[gEngine.leftBrightnessIconNodeID];
        lbp["m_Color.r"] = 1.0;
        lbp["m_Color.g"] = 1.0;
        lbp["m_Color.b"] = 1.0;
        lbp["m_Color.a"] = 1.0;
    }
    if (!gEngine.leftTorchIconNodeID.empty()) {
        // Left 4-tile column Slot #4 (PurchaseBtn, 299x145 down-right slanted keycap): centered Flashlight plane
        auto& lt = pose.transforms[gEngine.leftTorchIconNodeID];
        lt.active = true;
        lt.localPosition.reset();
        lt.positionComponents.clear();
        lt.anchoredPosition3D = Vec3{-11.0, 0.0, 0.0};
        lt.localScale = Vec3{1.0, 1.0, 1.0};
        auto& ltp = pose.properties[gEngine.leftTorchIconNodeID];
        ltp["m_Color.r"] = 1.0;
        ltp["m_Color.g"] = 1.0;
        ltp["m_Color.b"] = 1.0;
        ltp["m_Color.a"] = 1.0;
    }
    for (const auto& iconId : gEngine.rightBtnIconNodeIDs) {
        auto& it = pose.transforms[iconId];
        it.active = true;
        // Clear any animated localPosition / positionComponents so all 10 icons lock to exact (0, 0) center of Btn!
        it.localPosition.reset();
        it.positionComponents.clear();
        it.anchoredPosition3D = Vec3{0.0, 0.0, 0.0};
        it.localScale = Vec3{1.0, 1.0, 1.0};
        auto& ip = pose.properties[iconId];
        ip["m_Color.r"] = 1.0;
        ip["m_Color.g"] = 1.0;
        ip["m_Color.b"] = 1.0;
        ip["m_Color.a"] = 1.0;
    }
    if (!gEngine.topLeftRootNodeID.empty()) {
        // Upper-left 3-icon toolbar left-aligned with Battery capsule's ⚡ spine (mirroring LIVE NOTICE + Banner on right)
        auto& tlr = pose.transforms[gEngine.topLeftRootNodeID];
        tlr.active = true;
        tlr.localPosition.reset();
        tlr.positionComponents.clear();
        tlr.anchoredPosition3D = Vec3{478.0, -130.0, -114.0};
    }
    // Authentic tight in-game spacing for ⚙ (Btn4) / ✉ (Btn1) / ⚠ (Btn3): Δx = 76 units, aligned cleanly over Battery pill
    if (!gEngine.topLeftBtnGearID.empty()) {
        auto& g = pose.transforms[gEngine.topLeftBtnGearID];
        g.active = true;
        g.localPosition.reset();
        g.positionComponents.clear();
        g.anchoredPosition3D = Vec3{158.0, -73.0, 0.0};
    }
    if (!gEngine.topLeftBtnMailID.empty()) {
        auto& m = pose.transforms[gEngine.topLeftBtnMailID];
        m.active = true;
        m.localPosition.reset();
        m.positionComponents.clear();
        m.anchoredPosition3D = Vec3{234.0, -73.0, 0.0};
    }
    if (!gEngine.topLeftBtnAlertID.empty()) {
        auto& a = pose.transforms[gEngine.topLeftBtnAlertID];
        a.active = true;
        a.localPosition.reset();
        a.positionComponents.clear();
        a.anchoredPosition3D = Vec3{310.0, -73.0, 0.0};
    }
    if (!gEngine.topWeatherRootNodeID.empty()) {
        // Top-Center Weather & Temp dual capsules kept dead-centered on X=1520 above the top golden Watch rim (478+678=1156, -130-22=-152)
        auto& wr = pose.transforms[gEngine.topWeatherRootNodeID];
        wr.active = true;
        wr.localPosition.reset();
        wr.positionComponents.clear();
        wr.anchoredPosition3D = Vec3{678.0, -22.0, 0.0};
        wr.localScale = Vec3{1.0, 1.0, 1.0};
    }
    if (!gEngine.topWeatherNodeID.empty()) {
        auto& wt = pose.transforms[gEngine.topWeatherNodeID];
        wt.active = true;
        wt.localPosition.reset();
        wt.positionComponents.clear();
        wt.anchoredPosition3D = Vec3{0.0, 0.0, 0.0};
        wt.localScale = Vec3{1.0, 1.0, 1.0};
        auto& wp = pose.properties[gEngine.topWeatherNodeID];
        wp["m_Color.r"] = 1.0;
        wp["m_Color.g"] = 1.0;
        wp["m_Color.b"] = 1.0;
        wp["m_Color.a"] = 1.0;
    }
    if (!gEngine.topBatteryCellNodeID.empty()) {
        // Flat upright 1.10x Battery capsule shifted right along YellowRing arc (-650, 280): flush-left with ⚙ & balanced between icons & 解锁
        auto& bc = pose.transforms[gEngine.topBatteryCellNodeID];
        bc.active = true;
        bc.localPosition.reset();
        bc.positionComponents.clear();
        bc.anchoredPosition3D = Vec3{-650.0, 280.0, -433.0};
        bc.localRotation = kFlatUprightRot;
        bc.localScale = Vec3{1.10, 1.10, 1.0};
    }
    if (!gEngine.topBatteryNodeID.empty()) {
        auto& bt = pose.transforms[gEngine.topBatteryNodeID];
        bt.active = true;
        auto& bp = pose.properties[gEngine.topBatteryNodeID];
        bp["m_Color.r"] = 1.0;
        bp["m_Color.g"] = 1.0;
        bp["m_Color.b"] = 1.0;
        bp["m_Color.a"] = 1.0;
    }
    for (const auto& tlId : gEngine.topLeftIconNodeIDs) {
        auto& lt = pose.transforms[tlId];
        lt.active = true;
        auto& lp = pose.properties[tlId];
        lp["m_Color.r"] = 1.0;
        lp["m_Color.g"] = 1.0;
        lp["m_Color.b"] = 1.0;
        lp["m_Color.a"] = 1.0;
    }

    // Pixel-calibrated concentricity fix against untouched YellowRingNode visual center (1526.0, 935.7) on 3040x1904:
    //  1) YellowLineNode (z=-14): upstream (0,-28) sat +2.0px right & +24.3px low -> (-0.9, -16.4, -14.0) locks exact (1526.0, 935.7)
    //  2) MiddleRing01 (z=-50): upstream (0,-15) sat +6.5px right & -18px high (gapL=22 vs gapR=10) -> (-2.9, -23.4, -50.0) locks gapL=gapR=16px!
    //  3) TriagleNode (z=+70): upstream (0,0) sat +57.2px low & +19px wide -> (0.0, 26.2, 70.0), scale 0.945 keeps all 6 live-spinning 3D
    //     triangle_fx1 yellow triangles strictly concentric on YellowRingNode (never protruding below ENDFIELD or outside left!).
    // All other nodes (Content, YellowRingNode, ribbons, columns, HudBgShdow, DesktopAmbientMotion) stay 100% pure upstream!
    for (const auto& rid : gEngine.recenterRingNodeIDs) {
        if (const auto* rn = gEngine.runtimeInput->scene().node(rid)) {
            if (rn->name == "YellowLineNode") {
                auto& rt = pose.transforms[rid];
                rt.localPosition.reset();
                rt.positionComponents.clear();
                rt.anchoredPosition3D = Vec3{-0.9, -16.4, -14.0};
            } else if (rn->name == "MiddleRing01") {
                auto& rt = pose.transforms[rid];
                rt.localPosition.reset();
                rt.positionComponents.clear();
                // Exact concentric center matching YellowRingNode (midX=1540.4 vs 1540.6, midY=910.5 vs 910.4)
                rt.anchoredPosition3D = Vec3{-1.0, -23.2, -50.0};
            }
        }
    }
    // Mirror-symmetrize all 6 MiddleRing01 white arc segments (LeftLine01 (1..6)) on an exact R=488.0 circle
    // at ±32° / 0° / -32° (fixes upstream right-side +18u radius bloat, CW drop & top-right YellowRing collision!)
    static constexpr std::array<Vec3, 6> kWhiteArcAnc = {
        Vec3{ 413.85,  258.60, 0.0}, // LeftLine01 (1): Left-Top  (+148°)
        Vec3{ 488.00,    0.00, 0.0}, // LeftLine01 (2): Left-Mid  (+180°)
        Vec3{ 413.85, -258.60, 0.0}, // LeftLine01 (3): Left-Bot  (-148°)
        Vec3{-413.85,  258.60, 0.0}, // LeftLine01 (4): Right-Top (+32°)
        Vec3{-488.00,    0.00, 0.0}, // LeftLine01 (5): Right-Mid (  0°)
        Vec3{-413.85, -258.60, 0.0}, // LeftLine01 (6): Right-Bot (-32°)
    };
    static constexpr std::array<Quaternion, 6> kWhiteArcRot = {
        Quaternion{ 0.01396, -0.99990, 0.0, 0.0},
        Quaternion{-0.26219, -0.96502, 0.0, 0.0},
        Quaternion{ 0.51803,  0.85536, 0.0, 0.0},
        Quaternion{ 0.85536, -0.51803, 0.0, 0.0},
        Quaternion{ 0.96502, -0.26219, 0.0, 0.0},
        Quaternion{ 0.99990,  0.01396, 0.0, 0.0},
    };
    for (std::size_t i = 0; i < 6; ++i) {
        if (!gEngine.whiteRingArcNodeIDs[i].empty()) {
            auto& at = pose.transforms[gEngine.whiteRingArcNodeIDs[i]];
            at.localPosition.reset();
            at.positionComponents.clear();
            at.anchoredPosition3D = kWhiteArcAnc[i];
            at.localRotation = kWhiteArcRot[i];
        }
    }
    if (!gEngine.triagleNodeID.empty()) {
        auto& tt = pose.transforms[gEngine.triagleNodeID];
        tt.localPosition.reset();
        tt.positionComponents.clear();
        tt.anchoredPosition3D = Vec3{0.0, 26.2, 70.0};
        tt.localScale = Vec3{0.945, 0.945, 0.945};
    }

    // Apply buttery-smooth tactile 3D spring punch for ANY pressed/recently-tapped button
    gEngine.springs.erase(
        std::remove_if(gEngine.springs.begin(), gEngine.springs.end(),
            [tNow](const TactileSpring& s) { return !s.held && s.upTime >= 0.0 && (tNow - s.upTime) > 0.42; }),
        gEngine.springs.end());
    for (const auto& sp : gEngine.springs) {
        const auto* n = gEngine.runtimeInput->scene().node(sp.nodeID);
        if (!n) continue;
        const double mult = computeSpringScaleMultiplier(sp, tNow);
        if (std::abs(mult - 1.0) < 0.0005) continue;
        auto& tr = pose.transforms[sp.nodeID];
        Vec3 baseScale = tr.localScale.value_or(n->scale);
        tr.localScale = Vec3{baseScale[0] * mult, baseScale[1] * mult, baseScale[2]};
    }

    // Evaluate authentic Unity Selectable ColorTint tweens & DesktopHoverFeedback glow!
    const SourceFrameTints* tintsPtr = &SourceWatchFrameBuilder::emptyTints();
    if (gEngine.selectableColor) {
        const auto& tints = gEngine.selectableColor->colors(tNow);
        tintsPtr = &tints;
        if (gEngine.hoverFeedback) {
            for (const auto& [opId, opVal] : gEngine.hoverFeedback->opacities(tints)) {
                pose.properties[opId]["m_Color.a"] = opVal;
            }
        }
    }

    // Advance light-weighted silky damped scroll physics for the 14-tile right column
    if (gEngine.rScrollLastTime < 0.0) {
        gEngine.rScrollLastTime = tNow;
    }
    const double dtScroll = std::clamp(tNow - gEngine.rScrollLastTime, 0.0, 0.05);
    gEngine.rScrollLastTime = tNow;
    if (dtScroll > 0.0) {
        if (gEngine.rScrollDragging) {
            // Crisp, light-weighted follow behind finger (zero stutter, subtle mechanical smoothness)
            const double followAlpha = 1.0 - std::exp(-36.0 * dtScroll);
            gEngine.rScrollPos += (gEngine.rScrollTarget - gEngine.rScrollPos) * followAlpha;
        } else {
            // Smooth inertial glide + clean rubber-band return at edges
            if (std::abs(gEngine.rScrollVel) > 1e-4) {
                gEngine.rScrollPos += gEngine.rScrollVel * dtScroll;
                const bool outOfBounds = (gEngine.rScrollPos < 0.0 || gEngine.rScrollPos > 1.0);
                gEngine.rScrollVel *= std::exp((outOfBounds ? -19.0 : -6.4) * dtScroll);
                gEngine.rScrollPos = std::clamp(gEngine.rScrollPos, -0.28, 1.28);
                gEngine.rScrollTarget = std::clamp(gEngine.rScrollPos, 0.0, 1.0);
            }
            if (gEngine.rScrollPos < 0.0 || gEngine.rScrollPos > 1.0) {
                const double bound = std::clamp(gEngine.rScrollPos, 0.0, 1.0);
                const double springForce = (bound - gEngine.rScrollPos) * 84.0;
                gEngine.rScrollVel = (gEngine.rScrollVel + springForce * dtScroll) * std::exp(-14.5 * dtScroll);
                gEngine.rScrollPos += gEngine.rScrollVel * dtScroll;
                if (std::abs(bound - gEngine.rScrollPos) < 0.0005 && std::abs(gEngine.rScrollVel) < 0.002) {
                    gEngine.rScrollPos = bound;
                    gEngine.rScrollTarget = bound;
                    gEngine.rScrollVel = 0.0;
                }
            }
        }
    }
    const double scrollPos = gEngine.rScrollPos;
    const auto& frame = gEngine.frameBuilder->build(pose, cf.worldRoot, scrollPos, gEngine.navLayout.get(), *tintsPtr);
    gEngine.lastFrame = &frame;
    gEngine.presentation->update(frame, params);

    const auto commits = gEngine.presentation->stats().structuralCommits;
    if (!gEngine.gpuUploaded || commits != gEngine.lastStructuralCommit) {
        if (allowUpload) {
            gEngine.scene->upload(*gEngine.gpu);
            gEngine.gpuUploaded = true;
            gEngine.lastStructuralCommit = commits;
        }
    } else {
        gEngine.scene->flush(*gEngine.gpu);
    }
}

void applyCustomTextureToScene(const std::string& id, const CustomTextureEntry& entry) {
    if (!gEngine.scene) return;
    try {
        auto info = gEngine.scene->textureInfo(id);
        if (info.has_value() && !info->registered) {
            gEngine.scene->replaceTexture(id, entry.width, entry.height, entry.rgba, entry.revision);
        } else {
            gEngine.scene->registerTexture(id, entry.width, entry.height, entry.rgba, entry.revision);
        }
    } catch (const std::exception& e) {
        JLOGE("applyCustomTextureToScene(%s) failed: %s", id.c_str(), e.what());
    }
}
} // namespace

extern "C" {

JNIEXPORT void JNICALL
Java_com_y700_hudlock_poc_NativeWatchBridge_nativeRegisterTexture(
        JNIEnv* env, jclass, jstring jId, jint width, jint height, jbyteArray jRgba) {
    std::lock_guard<std::mutex> lock(gEngine.mu);
    if (!jId || !jRgba || width <= 0 || height <= 0) return;
    const std::string id = jstrToStd(env, jId);
    const jsize len = env->GetArrayLength(jRgba);
    if (len != width * height * 4) return;
    auto& entry = gEngine.customTextures[id];
    entry.width = static_cast<unsigned>(width);
    entry.height = static_cast<unsigned>(height);
    entry.rgba.resize(static_cast<std::size_t>(len));
    env->GetByteArrayRegion(jRgba, 0, len, reinterpret_cast<jbyte*>(entry.rgba.data()));
    entry.revision++;
    applyCustomTextureToScene(id, entry);
}

JNIEXPORT jboolean JNICALL
Java_com_y700_hudlock_poc_NativeWatchBridge_nativeInit(
        JNIEnv* env, jclass, jobject surface, jstring jShellDir, jstring jSpvDir) {
    std::lock_guard<std::mutex> lock(gEngine.mu);
    try {
        gEngine.ready = false;
        gEngine.gpuUploaded = false;
        gEngine.lastFrame = nullptr;
        gEngine.gpu.reset();
        gEngine.host.reset();
        if (gEngine.window) {
            ANativeWindow_release(gEngine.window);
            gEngine.window = nullptr;
        }

        const std::filesystem::path shellDir = jstrToStd(env, jShellDir);
        const std::filesystem::path spvDir = jstrToStd(env, jSpvDir);
        gEngine.window = ANativeWindow_fromSurface(env, surface);
        if (!gEngine.window) {
            JLOGE("ANativeWindow_fromSurface returned null");
            return JNI_FALSE;
        }

        JLOGI("Initializing EndfieldHUD.exe Vulkan Watch engine: shell=%s spv=%s",
              shellDir.c_str(), spvDir.c_str());

        gEngine.host = std::make_unique<VkAndroidHost>(gEngine.window, spvDir);
        gEngine.gpu = std::make_unique<SourceGraphics>(gEngine.host.get(), nullptr);

        if (!gEngine.scene) {
            CompiledSourceScene compiled{};
            compiled.file = shellDir / "catalog.ehscene";
            gEngine.scene = std::make_unique<SourceScene>(compiled);
            gEngine.baseParams = gEngine.scene->parameters();
            JLOGI("Loaded catalog.ehscene: bakedSize=%ux%u templates=%zu",
                  gEngine.baseParams.width, gEngine.baseParams.height, gEngine.scene->templates().size());
        }

        for (const auto& [texId, entry] : gEngine.customTextures) {
            applyCustomTextureToScene(texId, entry);
        }

        if (!gEngine.runtimeInput) {
            const auto rtDir = shellDir / "runtime-input";
            gEngine.runtimeInput = std::make_unique<WatchRuntimeInput>(rtDir);
            gEngine.watchAnim = std::make_unique<WatchAnimation>(
                gEngine.runtimeInput->scene(), gEngine.runtimeInput->library());
            gEngine.ambient = std::make_unique<DesktopAmbientMotion>(*gEngine.watchAnim, 0x20261202ULL);
            gEngine.navLayout = std::make_unique<DesktopNavigationLayout>(
                gEngine.runtimeInput->scene(), gEngine.runtimeInput->document(), 14);
            gEngine.scrollMotion.reset(1.0, 0.0);
            gEngine.rScrollPos = 1.0;
            gEngine.rScrollTarget = 1.0;
            gEngine.rScrollVel = 0.0;
            gEngine.rScrollDragging = false;
            gEngine.rScrollLastTime = -1.0;

            // Authentic upstream EndfieldHUD button Animator + SelectableColor + HoverFeedback!
            gEngine.buttonAnim = std::make_unique<ButtonAnimation>(
                gEngine.runtimeInput->scene(), gEngine.runtimeInput->library(),
                gEngine.runtimeInput->animators(), gEngine.runtimeInput->controllerTransitions());
            gEngine.selectableColor = std::make_unique<SelectableColor>(
                gEngine.runtimeInput->scene(), gEngine.runtimeInput->document());
            gEngine.hoverFeedback = std::make_unique<DesktopHoverFeedback>(
                gEngine.runtimeInput->scene(), gEngine.runtimeInput->document(),
                *gEngine.selectableColor, gEngine.runtimeInput->profile());

            gEngine.animatorRootSet.clear();
            for (const auto& aid : gEngine.buttonAnim->instanceIDs()) {
                if (const auto* an = gEngine.runtimeInput->scene().node(aid)) {
                    if (an->path.find("MoneyCellRoot") != std::string::npos ||
                        an->path.find("TopLeftBtn2") != std::string::npos) {
                        continue;
                    }
                }
                gEngine.animatorRootSet.insert(aid);
            }
            gEngine.selectableButtonSet.clear();
            for (const auto& sid : gEngine.selectableColor->instanceIDs()) {
                if (const auto* sn = gEngine.runtimeInput->scene().node(sid)) {
                    if (sn->path.find("MoneyCellRoot") != std::string::npos ||
                        sn->path.find("TopLeftBtn2") != std::string::npos) {
                        continue;
                    }
                }
                gEngine.selectableButtonSet.insert(sid);
            }

            auto settings = gEngine.runtimeInput->desktopSettings();
            // Apply authentic HoverHint soft edge opacity
            for (const auto& edgeId : gEngine.hoverFeedback->sideEdgeIDs()) {
                settings.graphicStyles[edgeId].opacity = DesktopHoverFeedback::sideEdgeOpacity;
            }

            gEngine.contentNodeID.clear();
            gEngine.bannerNodeID.clear();
            gEngine.bannerBgNodeID.clear();
            gEngine.rightTechlineYellowID.clear();
            gEngine.leftTechlineYellowID.clear();
            gEngine.leftTechline0ID.clear();
            gEngine.leftWhiteTechlineIDs.clear();
            gEngine.leftColNodeID.clear();
            gEngine.rightScrollNodeID.clear();
            gEngine.rightDecoLineNodeID.clear();
            gEngine.hudBgShdowNodeID.clear();
            gEngine.triagleNodeID.clear();
            gEngine.centerClockNodeID.clear();
            gEngine.playInfoPosNodeID.clear();
            gEngine.quitBtnNodeID.clear();
            gEngine.leftUnlockIconNodeID.clear();
            gEngine.leftVolumeIconNodeID.clear();
            gEngine.leftBrightnessIconNodeID.clear();
            gEngine.leftTorchIconNodeID.clear();
            gEngine.topLeftRootNodeID.clear();
            gEngine.topLeftBtnGearID.clear();
            gEngine.topLeftBtnMailID.clear();
            gEngine.topLeftBtnAlertID.clear();
            gEngine.topWeatherRootNodeID.clear();
            gEngine.topWeatherNodeID.clear();
            gEngine.topBatteryCellNodeID.clear();
            gEngine.topBatteryNodeID.clear();
            gEngine.topLeftIconNodeIDs.clear();
            gEngine.recenterRingNodeIDs.clear();
            gEngine.whiteRingArcNodeIDs.fill({});
            gEngine.rightBtnIconNodeIDs.clear();
            gEngine.rowPoolButtonSet.clear();

            const std::string bannerPrefix = "WatchPanel_PC/Content/WatchNode/canvas_watch/RightBottomNode/BannerNode";
            const std::string profilePrefix = "WatchPanel_PC/Content/WatchNode/canvas_watch/LeftBottomNode/PlayInfoPosNode/PlayInfoBp13Cell";
            static const std::array<const char*, 14> kRightBtnPrefixes = {
                "/RightBotton/Group1/AdventureBookBtnShadow/Btn", // 0: WLAN
                "/RightBotton/Group1/BattlePassShadow/Btn",       // 1: Bluetooth
                "/RightBotton/Group2/DomainBtnShadow/Btn",        // 2: Auto-Rotate
                "/RightBotton/Group2/FriendBtn1Shadow/Btn",       // 3: Mute
                "/RightBotton/Group3/EquipBtnShadow/Btn",         // 4: NetEase Music
                "/RightBotton/Group3/CharfomationBtnNode/Btn",    // 5: Schedule
                "/RightBotton/Group4/WikiBtnShadow/Btn",          // 6: Camera
                "/RightBotton/Group4/ValuablesBtnShadow/Btn",     // 7: Bilibili
                "/RightBotton/Group5/StarShopBtnShadow/Btn",      // 8: Settings
                "/RightBotton/Group5/NarrateBtnShadow/Btn",       // 9: VPN
                "/RightBotton/Group6/BackPackBtnShadow/Btn",      // 10: WeChat
                "/RightBotton/Group6/AchievementBtn2Shadow/Btn",  // 11: QQ
                "/RightBotton/Group7/GemEnhanceBtnShadow/Btn",    // 12: Gallery
                "/RightBotton/Group7/MissionBtnShadow/Btn",       // 13: Calculator
            };

            for (const auto& n : gEngine.runtimeInput->scene().nodes()) {
                if (n.name.find("RedDot") != std::string::npos) {
                    settings.hiddenNodes.insert(n.id);
                }
                // Globally disable ALL PC hover/focus yellow glow frames (HoverHint/NaviHint/Img) across every button!
                if (n.path.find("/HoverHint") != std::string::npos) {
                    settings.hiddenNodes.insert(n.id);
                }
                if (n.path.find("/RightBotton/") != std::string::npos && gEngine.animatorRootSet.contains(n.id)) {
                    gEngine.rowPoolButtonSet.insert(n.id);
                }

                // 0) Custom 10 Right-Side Endfield Industrial Action Keycap Icons (2x HiDPI 256x256 -> 132x132 inside 143x143 keycap)
                if (n.path.find("/RightBotton/Group") != std::string::npos) {
                    for (std::size_t idx = 0; idx < kRightBtnPrefixes.size(); ++idx) {
                        const std::string pfx = kRightBtnPrefixes[idx];
                        if (n.path.ends_with(pfx + "/Icon")) {
                            const std::string texKey = "desktop.rbtn." + std::to_string(idx);
                            if (gEngine.customTextures.count(texKey)) {
                                settings.hiddenNodes.erase(n.id);
                                const auto& e = gEngine.customTextures[texKey];
                                settings.images[n.id] = SourceDesktopImage{texKey, {(float)e.width, (float)e.height}, Vec2{126.0, 126.0}};
                                gEngine.rightBtnIconNodeIDs.push_back(n.id);
                            }
                            break;
                        } else if (n.path.ends_with(pfx + "/Text") || n.path.ends_with(pfx + "/LockIcon")) {
                            settings.hiddenNodes.insert(n.id);
                            break;
                        }
                    }
                }

                // 0.5) Left 4-tile column Slot #1 (CharInfoBtn): exact GitHub EndfieldHUD scale (360x260 -> 240x173.3 = 1.50px/unit)
                if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/LeftBottomNode/LeftBottomNode01/CharInfoBtnNode/CharInfoBtnShadow/Btn/Icon" &&
                    gEngine.customTextures.count("desktop.lbtn.0")) {
                    settings.hiddenNodes.erase(n.id);
                    const auto& e = gEngine.customTextures["desktop.lbtn.0"];
                    settings.images[n.id] = SourceDesktopImage{"desktop.lbtn.0", {(float)e.width, (float)e.height}, Vec2{240.0, 173.3}};
                    gEngine.leftUnlockIconNodeID = n.id;
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/LeftBottomNode/LeftBottomNode01/CharInfoBtnNode/CharInfoBtnShadow/Btn/Text" ||
                           n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/LeftBottomNode/LeftBottomNode01/CharInfoBtnNode/CharInfoBtnShadow/Btn/LockIcon") {
                    settings.hiddenNodes.insert(n.id);
                }

                // 0.52) Left 4-tile column Slot #2 (ActivityBtn -> Multi-Channel Audio Mixer / 音量): 348x260 -> 232x173.3
                if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/LeftBottomNode/LeftBottomNode01/ActivityBtnNode/ActivityBtnShadow/Btn/Icon" &&
                    gEngine.customTextures.count("desktop.lbtn.1")) {
                    settings.hiddenNodes.erase(n.id);
                    const auto& e = gEngine.customTextures["desktop.lbtn.1"];
                    settings.images[n.id] = SourceDesktopImage{"desktop.lbtn.1", {(float)e.width, (float)e.height}, Vec2{232.0, 173.3}};
                    gEngine.leftVolumeIconNodeID = n.id;
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/LeftBottomNode/LeftBottomNode01/ActivityBtnNode/ActivityBtnShadow/Btn/Text" ||
                           n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/LeftBottomNode/LeftBottomNode01/ActivityBtnNode/ActivityBtnShadow/Btn/LockIcon") {
                    settings.hiddenNodes.insert(n.id);
                }

                // 0.55) Left 4-tile column Slot #3 (GachaBtn/Icon01 -> Display Brightness Console / 亮度): 348x260 -> 232x173.3
                if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/LeftBottomNode/LeftBottomNode01/GachaBtnNode/GachaBtnShadow/Btn/Icon01" &&
                    gEngine.customTextures.count("desktop.lbtn.2")) {
                    settings.hiddenNodes.erase(n.id);
                    const auto& e = gEngine.customTextures["desktop.lbtn.2"];
                    settings.images[n.id] = SourceDesktopImage{"desktop.lbtn.2", {(float)e.width, (float)e.height}, Vec2{232.0, 173.3}};
                    gEngine.leftBrightnessIconNodeID = n.id;
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/LeftBottomNode/LeftBottomNode01/GachaBtnNode/GachaBtnShadow/Btn/Text" ||
                           n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/LeftBottomNode/LeftBottomNode01/GachaBtnNode/GachaBtnShadow/Btn/LockIcon") {
                    settings.hiddenNodes.insert(n.id);
                }

                // 0.6) Left 4-tile column Slot #4 (PurchaseBtn, bottom 299x145 tile -> Flashlight / 手电筒):
                //      Exact 1.50 px/canvas-unit scale (360x216 -> 240x144) fitting cleanly inside PurchaseBtn's lower trapezoid
                if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/LeftBottomNode/LeftBottomNode01/PurchaseNode/PurchaseBtnNode/Btn/Icon" &&
                    gEngine.customTextures.count("desktop.lbtn.3")) {
                    settings.hiddenNodes.erase(n.id);
                    const auto& e = gEngine.customTextures["desktop.lbtn.3"];
                    settings.images[n.id] = SourceDesktopImage{"desktop.lbtn.3", {(float)e.width, (float)e.height}, Vec2{240.0, 144.0}};
                    gEngine.leftTorchIconNodeID = n.id;
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/LeftBottomNode/LeftBottomNode01/PurchaseNode/PurchaseBtnNode/Btn/Text" ||
                           n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/LeftBottomNode/LeftBottomNode01/PurchaseNode/PurchaseBtnNode/Btn/LockIcon") {
                    settings.hiddenNodes.insert(n.id);
                }

                // 1) Enlarged Central Core Holographic Digital Clock + Top Class Alert Box + Lower Incoming Toast
                if (n.path == "WatchPanel_PC/Content/WatchNode/EndfieldLogo" && gEngine.customTextures.count("desktop.center.clock")) {
                    settings.hiddenNodes.erase(n.id);
                    gEngine.centerClockNodeID = n.id;
                    const auto& e = gEngine.customTextures["desktop.center.clock"];
                    settings.images[n.id] = SourceDesktopImage{"desktop.center.clock", {(float)e.width, (float)e.height}, Vec2{770.0, 737.0}};
                }
                // 2) Top-Right Notification Carousel Banner
                else if (n.path == bannerPrefix) {
                    settings.hiddenNodes.erase(n.id);
                    gEngine.bannerNodeID = n.id;
                } else if (n.path == bannerPrefix + "/Bg" && gEngine.customTextures.count("desktop.banner.bg")) {
                    const auto& e = gEngine.customTextures["desktop.banner.bg"];
                    gEngine.bannerBgNodeID = n.id;
                    settings.images[n.id] = SourceDesktopImage{"desktop.banner.bg", {(float)e.width, (float)e.height}, Vec2{376.0, 144.0}};
                } else if (n.path == bannerPrefix + "/News_Deco" && gEngine.customTextures.count("desktop.banner.news")) {
                    const auto& e = gEngine.customTextures["desktop.banner.news"];
                    settings.images[n.id] = SourceDesktopImage{"desktop.banner.news", {(float)e.width, (float)e.height}, Vec2{184.0, 21.0}};
                } else if ((n.path == bannerPrefix + "/PageTabList/Content/PageTabCell/OnNode" ||
                            n.path == bannerPrefix + "/PageTabList/Content/PageTabCell/OffNode") &&
                           gEngine.customTextures.count("desktop.banner.prgs")) {
                    const auto& e = gEngine.customTextures["desktop.banner.prgs"];
                    settings.images[n.id] = SourceDesktopImage{"desktop.banner.prgs", {(float)e.width, (float)e.height}, Vec2{66.0, 8.0}};
                } else if (n.path == bannerPrefix + "/Shadow" ||
                           n.path == bannerPrefix + "/BannerList/BannerCell/Light" ||
                           n.path == bannerPrefix + "/scan_vfx" ||
                           n.path == bannerPrefix + "/HoverHint") {
                    settings.hiddenNodes.insert(n.id);
                }
                // 3) Hide ALL old game Character ID Card sub-assets inside PlayInfoBp13Cell so ONLY our
                //    dedicated 2x HiDPI pure-white NetEase Music Player (BgImage) renders cleanly!
                else if (n.path.starts_with(profilePrefix + "/PlayerInfo/") &&
                         (n.name == "CommonPlayerHead" || n.name == "RightBtn" || n.name == "DecoNode" ||
                          n.name == "Deco06" || n.name == "LevelSliderBG" || n.name == "ManagerName" ||
                          n.name == "ManagerNumber" || n.name == "EmptyNode")) {
                    settings.hiddenNodes.insert(n.id);
                } else if (n.path == profilePrefix + "/Light") {
                    settings.hiddenNodes.insert(n.id);
                }

                // 3.5) Restore Top-Arc Authentic Endfield HUD Modules:
                //      (a) TopLeftBtnNode (Btn4/Btn1/Btn3): Settings (gear) / Mail / Alert icon cluster
                //      (b) TopLeftBtn2 (unconstrained same-plane sibling at x=670, y=-73): live Weather & Temp dual-pill bar
                //      (c) MoneyCellRoot (repositioned cleanly to upper-left inner golden ring): live Battery capsule [⚡] XX/100 (+)
                if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/TopLeftBtnNode") {
                    settings.hiddenNodes.erase(n.id);
                    gEngine.topLeftRootNodeID = n.id;
                } else if (n.path.starts_with("WatchPanel_PC/Content/WatchNode/canvas_watch/TopLeftBtnNode/")) {
                    if (n.path.ends_with("/TopLeftBtn4")) {
                        settings.hiddenNodes.erase(n.id);
                        gEngine.topLeftBtnGearID = n.id;
                    } else if (n.path.ends_with("/TopLeftBtn1")) {
                        settings.hiddenNodes.erase(n.id);
                        gEngine.topLeftBtnMailID = n.id;
                    } else if (n.path.ends_with("/TopLeftBtn3")) {
                        settings.hiddenNodes.erase(n.id);
                        gEngine.topLeftBtnAlertID = n.id;
                    } else if (n.path.ends_with("/TopLeftBtn4/btn_4Node/btn/Icon") && gEngine.customTextures.count("desktop.top.gear")) {
                        settings.hiddenNodes.erase(n.id);
                        const auto& e = gEngine.customTextures["desktop.top.gear"];
                        settings.images[n.id] = SourceDesktopImage{"desktop.top.gear", {(float)e.width, (float)e.height}, Vec2{56.0, 56.0}};
                        gEngine.topLeftIconNodeIDs.push_back(n.id);
                    } else if (n.path.ends_with("/TopLeftBtn1/btn_1Node/btn/Icon") && gEngine.customTextures.count("desktop.top.mail")) {
                        settings.hiddenNodes.erase(n.id);
                        const auto& e = gEngine.customTextures["desktop.top.mail"];
                        settings.images[n.id] = SourceDesktopImage{"desktop.top.mail", {(float)e.width, (float)e.height}, Vec2{56.0, 56.0}};
                        gEngine.topLeftIconNodeIDs.push_back(n.id);
                    } else if (n.path.ends_with("/TopLeftBtn3/btn_3Node/btn/Icon") && gEngine.customTextures.count("desktop.top.alert")) {
                        settings.hiddenNodes.erase(n.id);
                        const auto& e = gEngine.customTextures["desktop.top.alert"];
                        settings.images[n.id] = SourceDesktopImage{"desktop.top.alert", {(float)e.width, (float)e.height}, Vec2{56.0, 56.0}};
                        gEngine.topLeftIconNodeIDs.push_back(n.id);
                    } else if (n.path.ends_with("/TopLeftBtn2")) {
                        settings.hiddenNodes.erase(n.id);
                        gEngine.topWeatherRootNodeID = n.id;
                    } else if (n.path.ends_with("/TopLeftBtn2/btn_2Node/btn")) {
                        if (gEngine.customTextures.count("desktop.top.weather")) {
                            settings.hiddenNodes.erase(n.id);
                            const auto& e = gEngine.customTextures["desktop.top.weather"];
                            settings.images[n.id] = SourceDesktopImage{"desktop.top.weather", {(float)e.width, (float)e.height}, Vec2{466.0, 66.0}};
                            gEngine.topWeatherNodeID = n.id;
                        }
                    } else if (n.path.ends_with("/TopLeftBtn2/btn_2Node/btn/Icon") ||
                               (n.path.find("/TopLeftBtn2/") != std::string::npos &&
                                n.path.find("/HoverHint") != std::string::npos)) {
                        settings.hiddenNodes.insert(n.id);
                    } else if (n.name == "Shadow" || n.name == "Line") {
                        settings.hiddenNodes.insert(n.id);
                    }
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/MoneyCellRoot") {
                    settings.hiddenNodes.erase(n.id);
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/MoneyCellRoot/MoneyCell") {
                    settings.hiddenNodes.erase(n.id);
                    gEngine.topBatteryCellNodeID = n.id;
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/MoneyCellRoot/MoneyCell/ContentNode") {
                    settings.hiddenNodes.erase(n.id);
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/MoneyCellRoot/MoneyCell/ContentNode/Icon" &&
                           gEngine.customTextures.count("desktop.top.battery")) {
                    settings.hiddenNodes.erase(n.id);
                    gEngine.topBatteryNodeID = n.id;
                    const auto& e = gEngine.customTextures["desktop.top.battery"];
                    settings.images[n.id] = SourceDesktopImage{"desktop.top.battery", {(float)e.width, (float)e.height}, Vec2{242.0, 68.0}};
                } else if (n.path.starts_with("WatchPanel_PC/Content/WatchNode/MoneyCellRoot/")) {
                    // Hide EVERY legacy child of MoneyCellRoot (including displaced MoneyCellRoot/HoverHint glow frame,
                    // KeyHint, Selected, AddBtn, TipsNode, BG, Text, Deco, HotArea) so tapping battery NEVER spawns stray frames!
                    settings.hiddenNodes.insert(n.id);
                }

                // 4) Explicitly keep BlueRingNode intro diagonal crosshairs hidden (prevent white crossing lines!)
                if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/MiddleDecoNode/BlueRingNode/Mid_Blue/Line01" ||
                    n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/MiddleDecoNode/BlueRingNode/Mid_Blue/Line02" ||
                    n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/MiddleDecoNode/BlueRingNode/Mid_Blue/Line04") {
                    settings.hiddenNodes.insert(n.id);
                }

                // 5) Lower opacity of underlying center textures (cyan rings & white dot matrix) multiplicatively
                //    via graphicStyles so the larger central clock commands full visual focus — while keeping
                //    MiddleRing01 (authentic luminous WHITE ring) at full official-game brightness!
                if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/MiddleDecoNode/BlueRingNode/Mid_Blue" ||
                    n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/MiddleDecoNode/BlackNode/Deco" ||
                    n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/MiddleDecoNode/YellowRingNode/Dot_Bottom" ||
                    n.path.starts_with("WatchPanel_PC/Content/WatchNode/Watch_Dot/")) {
                    settings.graphicStyles[n.id].opacity = 0.22f;
                }

                // 6) Track structural nodes for leveling, concentric rings, QuitBtn & Music Player
                if (n.path == "WatchPanel_PC/Content") {
                    gEngine.contentNodeID = n.id;
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/LeftBottomNode/PlayInfoPosNode") {
                    gEngine.playInfoPosNodeID = n.id;
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/LeftBottomNode/QuitBtnNode") {
                    gEngine.quitBtnNodeID = n.id;
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/MiddleDecoNode/TriagleNode") {
                    gEngine.triagleNodeID = n.id;
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/HudBgShdow") {
                    gEngine.hudBgShdowNodeID = n.id;
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/LeftBottomNode/LeftBottomNode01") {
                    gEngine.leftColNodeID = n.id;
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/RightBottomNode/ScrollView") {
                    gEngine.rightScrollNodeID = n.id;
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/RightBottomNode/DecoLine") {
                    gEngine.rightDecoLineNodeID = n.id;
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/MiddleDecoNode/TechLineNode/LeftTechline") {
                    gEngine.leftTechline0ID = n.id;
                    gEngine.leftWhiteTechlineIDs.push_back(n.id);
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/MiddleDecoNode/TechLineNode/LeftTechline1" ||
                           n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/MiddleDecoNode/TechLineNode/LeftTechline3" ||
                           n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/MiddleDecoNode/TechLineNode/LeftTechline4") {
                    gEngine.leftWhiteTechlineIDs.push_back(n.id);
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/MiddleDecoNode/TechLineNode/RightTechlineYellow") {
                    settings.hiddenNodes.erase(n.id);
                    gEngine.rightTechlineYellowID = n.id;
                } else if (n.path == "WatchPanel_PC/Content/WatchNode/canvas_watch/MiddleDecoNode/TechLineNode/LeftTechlineYellow") {
                    settings.hiddenNodes.erase(n.id);
                    gEngine.leftTechlineYellowID = n.id;
                } else if (n.path.starts_with("WatchPanel_PC/Content/WatchNode/canvas_watch/MiddleDecoNode/") &&
                           (n.name == "BlackNode" || n.name == "YellowRingNode" || n.name == "BlueRingNode" ||
                            n.name == "MeshNode" || n.name == "MiddleRing01" || n.name == "YellowLineNode")) {
                    gEngine.recenterRingNodeIDs.push_back(n.id);
                } else if (n.path.starts_with("WatchPanel_PC/Content/WatchNode/canvas_watch/MiddleDecoNode/MiddleRing01/LeftLine01 (")) {
                    for (std::size_t idx = 0; idx < 6; ++idx) {
                        const std::string exact = "WatchPanel_PC/Content/WatchNode/canvas_watch/MiddleDecoNode/MiddleRing01/LeftLine01 (" + std::to_string(idx + 1) + ")";
                        if (n.path == exact) {
                            gEngine.whiteRingArcNodeIDs[idx] = n.id;
                            break;
                        }
                    }
                }
            }
            JLOGI("Configured Watch: animators=%zu selectables=%zu recenteredRings=%zu hiddenNodes=%zu",
                  gEngine.animatorRootSet.size(), gEngine.selectableButtonSet.size(),
                  gEngine.recenterRingNodeIDs.size(), settings.hiddenNodes.size());

            gEngine.frameBuilder = std::make_unique<SourceWatchFrameBuilder>(
                gEngine.runtimeInput->scene(), gEngine.runtimeInput->document(),
                gEngine.runtimeInput->resources(), std::move(settings));
            gEngine.presentation = std::make_unique<WatchMaterialPresentation>(*gEngine.scene);
        }

        const auto ext = gEngine.host->extent();
        buildCameraAndFrame(ext.width, ext.height, 0.0f, 0.0f, 0.0f, true);

        const auto st = gEngine.gpu->stats();
        JLOGI("LIVE FRAME UPLOAD COMPLETE: meshes=%zu textures=%zu pipelines=%zu uniforms=%zu draws=%zu commits=%llu",
              st.meshes, st.textures, st.pipelines, st.uniforms, st.draws,
              (unsigned long long)gEngine.presentation->stats().structuralCommits);

        gEngine.ready = true;
        return JNI_TRUE;
    } catch (const std::exception& e) {
        JLOGE("nativeInit exception: %s", e.what());
        gEngine.ready = false;
        return JNI_FALSE;
    }
}

JNIEXPORT jstring JNICALL
Java_com_y700_hudlock_poc_NativeWatchBridge_nativeOnTouch(
        JNIEnv* env, jclass, jint action, jfloat x, jfloat y, jfloat timeSeconds) {
    std::lock_guard<std::mutex> lock(gEngine.mu);
    if (!gEngine.ready || !gEngine.lastFrame || !gEngine.runtimeInput || gEngine.lastW == 0 || gEngine.lastH == 0) {
        return env->NewStringUTF("");
    }
    const double t = std::max(gEngine.lastTimeSeconds, static_cast<double>(timeSeconds));
    const auto hitOpt = gEngine.lastFrame->buttonAt(
        Point{static_cast<double>(x), static_cast<double>(y)},
        gEngine.lastVP,
        Rect{0.0, 0.0, static_cast<double>(gEngine.lastW), static_cast<double>(gEngine.lastH)});

    std::string hitID = hitOpt ? std::string(*hitOpt) : std::string{};
    std::string hitPath;
    if (!hitID.empty()) {
        if (const auto* n = gEngine.runtimeInput->scene().node(hitID)) {
            hitPath = n->path;
        }
    }

    // Android MotionEvent constants: 0 = ACTION_DOWN, 1 = ACTION_UP, 2 = ACTION_MOVE, 3 = ACTION_CANCEL
    if (action == 0) { // ACTION_DOWN
        // Reset any previous pulse cleanly
        clearPulseIfExpired(t + 10.0);
        gEngine.pressedRawButtonID = hitID;
        gEngine.pressedAnimRootID = resolveAncestorInSet(hitID, gEngine.animatorRootSet);
        gEngine.pressedSelectableID = resolveAncestorInSet(hitID, gEngine.selectableButtonSet);

        if (!gEngine.pressedAnimRootID.empty() && gEngine.buttonAnim) {
            gEngine.buttonAnim->setHovered(true, gEngine.pressedAnimRootID, t);
            gEngine.buttonAnim->setState(ButtonState::pressed, gEngine.pressedAnimRootID, t);
        }
        if (!gEngine.pressedSelectableID.empty() && gEngine.selectableColor) {
            gEngine.selectableColor->setState(SelectableState::pressed, gEngine.pressedSelectableID, t);
        }
        const auto springNode = resolveSpringNodeForHit(hitID);
        if (!springNode.empty()) {
            triggerSpringDown(springNode, t);
        }
        if (!hitPath.empty()) {
            JLOGI("BUTTON_ANIM_DOWN path=%s anim=%s sel=%s",
                  hitPath.c_str(),
                  gEngine.pressedAnimRootID.empty() ? "none" : "yes",
                  gEngine.pressedSelectableID.empty() ? "none" : "yes");
        }
    } else if (action == 2) { // ACTION_MOVE (live hover/slide highlight if finger drags across buttons)
        if (hitID != gEngine.pressedRawButtonID) {
            if (!gEngine.pressedAnimRootID.empty() && gEngine.buttonAnim) {
                gEngine.buttonAnim->setHovered(false, gEngine.pressedAnimRootID, t);
                gEngine.buttonAnim->setState(ButtonState::normal, gEngine.pressedAnimRootID, t);
            }
            if (!gEngine.pressedSelectableID.empty() && gEngine.selectableColor) {
                gEngine.selectableColor->setState(SelectableState::normal, gEngine.pressedSelectableID, t);
            }
            releaseAllHeldSprings(t);

            gEngine.pressedRawButtonID = hitID;
            gEngine.pressedAnimRootID = resolveAncestorInSet(hitID, gEngine.animatorRootSet);
            gEngine.pressedSelectableID = resolveAncestorInSet(hitID, gEngine.selectableButtonSet);

            if (!gEngine.pressedAnimRootID.empty() && gEngine.buttonAnim) {
                gEngine.buttonAnim->setHovered(true, gEngine.pressedAnimRootID, t);
                gEngine.buttonAnim->setState(ButtonState::highlighted, gEngine.pressedAnimRootID, t);
            }
            if (!gEngine.pressedSelectableID.empty() && gEngine.selectableColor) {
                gEngine.selectableColor->setState(SelectableState::highlighted, gEngine.pressedSelectableID, t);
            }
            const auto springNode = resolveSpringNodeForHit(hitID);
            if (!springNode.empty()) {
                triggerSpringDown(springNode, t);
            }
        }
    } else if (action == 1) { // ACTION_UP -> Transition Pressed -> brief Highlighted glow pulse -> Normal
        if (!gEngine.pressedAnimRootID.empty() && gEngine.buttonAnim) {
            gEngine.buttonAnim->setState(ButtonState::highlighted, gEngine.pressedAnimRootID, t);
            gEngine.buttonAnim->setHovered(true, gEngine.pressedAnimRootID, t);
            gEngine.pulseAnimRootID = gEngine.pressedAnimRootID;
            gEngine.pulseUntilTime = t + 0.24;
        }
        if (!gEngine.pressedSelectableID.empty() && gEngine.selectableColor) {
            gEngine.selectableColor->setState(SelectableState::highlighted, gEngine.pressedSelectableID, t);
            gEngine.pulseSelectableID = gEngine.pressedSelectableID;
            gEngine.pulseUntilTime = t + 0.24;
        }
        releaseAllHeldSprings(t);
        gEngine.pressedRawButtonID.clear();
        gEngine.pressedAnimRootID.clear();
        gEngine.pressedSelectableID.clear();
    } else if (action == 3) { // ACTION_CANCEL
        if (!gEngine.pressedAnimRootID.empty() && gEngine.buttonAnim) {
            gEngine.buttonAnim->setHovered(false, gEngine.pressedAnimRootID, t);
            gEngine.buttonAnim->setState(ButtonState::normal, gEngine.pressedAnimRootID, t);
        }
        if (!gEngine.pressedSelectableID.empty() && gEngine.selectableColor) {
            gEngine.selectableColor->setState(SelectableState::normal, gEngine.pressedSelectableID, t);
        }
        if (gEngine.frameBuilder) {
            gEngine.frameBuilder->setDesktopRaisedButton(std::nullopt);
        }
        releaseAllHeldSprings(t);
        gEngine.pressedRawButtonID.clear();
        gEngine.pressedAnimRootID.clear();
        gEngine.pressedSelectableID.clear();
    }

    return env->NewStringUTF(hitPath.c_str());
}

JNIEXPORT void JNICALL
Java_com_y700_hudlock_poc_NativeWatchBridge_nativeOnRightListScroll(
        JNIEnv*, jclass, jint phase, jfloat deltaYFrac, jfloat flingYFrac, jfloat /*timeSeconds*/) {
    std::lock_guard<std::mutex> lock(gEngine.mu);
    if (!gEngine.ready || !gEngine.navLayout) return;
    double hiddenLength = 225.2;
    if (gEngine.lastFrame && gEngine.lastFrame->layoutReport.scroll &&
        gEngine.lastFrame->layoutReport.scroll->hiddenLength > 1.0) {
        hiddenLength = gEngine.lastFrame->layoutReport.scroll->hiddenLength;
    }
    const double vpHeight = std::max(100.0, gEngine.navLayout->viewportHeight());
    // 0.92x responsive travel with subtle refined weight (zero sluggishness!)
    const double scaleToNorm = (vpHeight / std::max(1.0, hiddenLength)) * 0.92;

    if (phase == 0 || phase == 1) { // Drag began / changed
        if (!gEngine.rScrollDragging) {
            gEngine.rScrollDragging = true;
            gEngine.rScrollTarget = gEngine.rScrollPos;
            gEngine.rScrollVel = 0.0;
        }
        double deltaNorm = static_cast<double>(deltaYFrac) * scaleToNorm;
        // Gentle progressive rubber-band resistance when pulling past top (1.0) or bottom (0.0)
        if ((gEngine.rScrollTarget > 1.0 && deltaNorm > 0.0) ||
            (gEngine.rScrollTarget < 0.0 && deltaNorm < 0.0)) {
            const double excess = (gEngine.rScrollTarget > 1.0)
                    ? (gEngine.rScrollTarget - 1.0)
                    : (-gEngine.rScrollTarget);
            deltaNorm /= (1.0 + excess * 3.8);
        }
        gEngine.rScrollTarget = std::clamp(gEngine.rScrollTarget + deltaNorm, -0.26, 1.26);
    } else if (phase == 2) { // Drag ended -> smooth inertial glide
        gEngine.rScrollDragging = false;
        gEngine.rScrollTarget = std::clamp(gEngine.rScrollTarget, 0.0, 1.0);
        const double velNorm = static_cast<double>(flingYFrac) * scaleToNorm;
        if (std::abs(velNorm) > 0.10) {
            gEngine.rScrollVel = std::clamp(velNorm * 0.85, -5.0, 5.0);
        } else {
            gEngine.rScrollVel = 0.0;
        }
    } else if (phase == 3) { // Cancelled
        gEngine.rScrollDragging = false;
        gEngine.rScrollTarget = std::clamp(gEngine.rScrollPos, 0.0, 1.0);
        gEngine.rScrollVel = 0.0;
    }
}

JNIEXPORT void JNICALL
Java_com_y700_hudlock_poc_NativeWatchBridge_nativeResize(
        JNIEnv*, jclass, jint width, jint height) {
    std::lock_guard<std::mutex> lock(gEngine.mu);
    if (!gEngine.ready || !gEngine.host || width <= 0 || height <= 0) return;
    try {
        gEngine.host->resize(static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    } catch (const std::exception& e) {
        JLOGE("nativeResize exception: %s", e.what());
    }
}

JNIEXPORT void JNICALL
Java_com_y700_hudlock_poc_NativeWatchBridge_nativeRenderFrame(
        JNIEnv*, jclass, jfloat timeSeconds, jfloat pitchDeg, jfloat rollDeg) {
    std::lock_guard<std::mutex> lock(gEngine.mu);
    if (!gEngine.ready || !gEngine.host || !gEngine.gpu || !gEngine.scene) return;
    try {
        const auto ext = gEngine.host->extent();
        buildCameraAndFrame(ext.width, ext.height, timeSeconds, pitchDeg, rollDeg, true);
        gEngine.gpu->renderTo(nullptr, ext.width, ext.height);
    } catch (const std::exception& e) {
        JLOGE("nativeRenderFrame exception: %s", e.what());
    }
}

JNIEXPORT jboolean JNICALL
Java_com_y700_hudlock_poc_NativeWatchBridge_nativeIsAnimating(JNIEnv*, jclass) {
    std::lock_guard<std::mutex> lock(gEngine.mu);
    if (!gEngine.ready) return JNI_FALSE;
    if (gEngine.rScrollDragging) return JNI_TRUE;
    if (std::abs(gEngine.rScrollVel) > 1e-3) return JNI_TRUE;
    if (gEngine.rScrollPos < -0.001 || gEngine.rScrollPos > 1.001) return JNI_TRUE;
    if (!gEngine.springs.empty()) return JNI_TRUE;
    if (gEngine.pulseUntilTime >= 0.0) return JNI_TRUE;
    return JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_y700_hudlock_poc_NativeWatchBridge_nativeDestroy(JNIEnv*, jclass) {
    std::lock_guard<std::mutex> lock(gEngine.mu);
    gEngine.ready = false;
    gEngine.gpuUploaded = false;
    gEngine.lastFrame = nullptr;
    gEngine.gpu.reset();
    gEngine.host.reset();
    if (gEngine.window) {
        ANativeWindow_release(gEngine.window);
        gEngine.window = nullptr;
    }
    JLOGI("Native Watch Vulkan surface destroyed cleanly (live scene cached).");
}

} // extern "C"
