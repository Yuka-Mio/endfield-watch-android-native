package com.y700.hudlock.poc;

import android.view.Surface;

/**
 * Android Java 侧与原生 C++20 / Vulkan 引擎 (libendfield_watch.so) 的 JNI 桥接类。
 *
 * <p>对应原生实现文件：{@code android_src/android_watch_jni.cpp}</p>
 *
 * <h3>核心职责：</h3>
 * <ul>
 *   <li>加载预编译的 {@code arm64-v8a/libendfield_watch.so} 原生共享库；</li>
 *   <li>向原生引擎注册/热更新动态 RGBA 贴图（中央时钟表盘、左右侧功能键、顶部天气/电量胶囊、通知轮播栏、音乐播放器卡片等）；</li>
 *   <li>将 Android {@link Surface}（ANativeWindow）、陀螺仪/手势视差倾角、触摸与右侧列表惯性滚动事件透传至 Vulkan 渲染管线。</li>
 * </ul>
 */
public final class NativeWatchBridge {
    private static volatile boolean loaded = false;

    static {
        try {
            // 加载 jniLibs/arm64-v8a/libendfield_watch.so
            System.loadLibrary("endfield_watch");
            loaded = true;
        } catch (Throwable t) {
            android.util.Log.e("Y700_VK_WATCH", "Failed to load libendfield_watch.so", t);
        }
    }

    private NativeWatchBridge() {}

    /**
     * @return 原生库 libendfield_watch.so 是否加载成功。
     */
    public static boolean isLoaded() {
        return loaded;
    }

    /**
     * 注册或热更新一个原生场景动态贴图槽位（线程安全，支持 60Hz 实时刷新）。
     *
     * <p>常用槽位 ID：</p>
     * <ul>
     *   <li>{@code desktop.center.clock} — 中央表盘动态内容（时钟 / 课表 / 电量 / 混音台 / 亮度 / 歌词）</li>
     *   <li>{@code desktop.lbtn.1} ~ {@code desktop.lbtn.3} — 左侧功能柱槽位 #2–#4（音量 / 亮度 / 手电筒）</li>
     *   <li>{@code desktop.rbtn.0} ~ {@code desktop.rbtn.9} — 右侧 10 个工业功能按键</li>
     *   <li>{@code desktop.top.weather} / {@code desktop.top.battery} — 顶部天气与电量胶囊</li>
     *   <li>{@code desktop.banner.bg} / {@code desktop.profile.background} — 右上公告栏与左下音乐卡片</li>
     * </ul>
     *
     * @param id           逻辑贴图槽位标识符
     * @param width        贴图宽度（像素）
     * @param height       贴图高度（像素）
     * @param rgbaBottomUp RGBA8888 原始字节数组（按场景 UV 约定自底向上排列）
     */
    public static native void nativeRegisterTexture(String id, int width, int height, byte[] rgbaBottomUp);

    /**
     * 初始化 Vulkan 渲染宿主机并加载 Watch 3D 场景数据包与 SPIR-V 着色器。
     *
     * @param surface  来自 SurfaceView.getHolder().getSurface() 的原生绘制表面
     * @param shellDir 包含 catalog.ehscene 与 runtime-input/ 的目录绝对路径
     * @param spvDir   包含 .spv 着色器二进制文件的目录绝对路径
     * @return 初始化是否成功
     */
    public static native boolean nativeInit(Surface surface, String shellDir, String spvDir);

    /**
     * 当 Android Surface 尺寸变化（如屏幕旋转或分辨率切换）时重建 Vulkan Swapchain。
     */
    public static native void nativeResize(int width, int height);

    /**
     * 驱动一帧 Vulkan 3D 场景更新与渲染提交。
     *
     * @param timeSeconds 单调递增运行时间（秒），用于驱动曲线动画、环境微动与弹簧物理
     * @param pitchDeg    俯仰视差角（度，融合陀螺仪与手指拖动）
     * @param rollDeg     横滚视差角（度，融合陀螺仪与手指拖动）
     */
    public static native void nativeRenderFrame(float timeSeconds, float pitchDeg, float rollDeg);

    /**
     * 将触摸事件透传至原生 3D 场景执行射线点击检测（Raycast）与按钮按压弹簧/变色反馈。
     *
     * @param action      Android MotionEvent.ACTION_DOWN / MOVE / UP / CANCEL
     * @param x           屏幕触控 X 坐标（像素）
     * @param y           屏幕触控 Y 坐标（像素）
     * @param timeSeconds 当前时间戳（秒）
     * @return 命中的 3D 场景节点路径（如包含 CharInfoBtn / QuitBtn / TopLeftBtn 等），未命中返回空串
     */
    public static native String nativeOnTouch(int action, float x, float y, float timeSeconds);

    /**
     * 驱动右侧 3D 功能按键列表的阻尼拖拽与惯性回弹滚动。
     *
     * @param phase       滚动阶段（0=开始, 1=拖动中, 2=松手惯性）
     * @param deltaYFrac  纵向位移比例
     * @param flingYFrac  松手瞬时纵向速度比例
     * @param timeSeconds 当前时间戳（秒）
     */
    public static native void nativeOnRightListScroll(int phase, float deltaYFrac, float flingYFrac, float timeSeconds);

    /**
     * 查询原生引擎当前是否仍处于活跃过渡动画/弹簧回弹/列表惯性阶段，用于 Java 侧动态调节高刷 VRR 帧率。
     */
    public static native boolean nativeIsAnimating();

    /**
     * 销毁 Vulkan 资源、释放 ANativeWindow 引用并清理全部原生场景状态。
     */
    public static native void nativeDestroy();
}
