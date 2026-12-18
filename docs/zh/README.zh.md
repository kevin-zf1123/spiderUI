# spiderUI

[English](../../README.md) · [公开类型](../../include/spiderui/ui.hpp) · [窗口接口](../../include/spiderui/window.hpp) · [组件示例](../../examples/gallery.cpp) · [BSD 三条款许可证](../../LICENSE)

spiderUI 是 C++20 保留模式控件库。应用持有业务模型，向每个窗口的场景提交绘制命令。SDL3 提供窗口表面、输入和 GPU 访问。由本库负责布局、事件分发、控件绘制、玻璃光学和窗口内的 GPU 资源。

## 构建库与组件示例

需要 CMake 3.25 或以上版本、C++20 编译器、为目标平台构建且启用 GPU 子系统的 SDL3 3.4，以及构建机上的 glslang。也可以在 `SPIDERUI_SPIRV_DIR` 放好 `ui.vert.spv` 和 `ui.frag.spv`，跳过本地着色器编译。Apple 平台另需构建机上的 `spirv-cross`。Linux 构建依赖 pkg-config、FreeType、HarfBuzz 和 Fontconfig。请安装界面所用文字的字体。

```sh
cmake -S . -B build/mac -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_PREFIX_PATH="$PWD/build/sdk" \
  -DCMAKE_INSTALL_PREFIX="$PWD/build/sdk" \
  -DSPIDERUI_EXAMPLES=ON -DSPIDERUI_TESTS=ON
cmake --build build/mac --target install
build/mac/spiderui_gallery
ctest --test-dir build/mac -R '^spiderui_(scene|dock|floating|switch|placement|catalog|optics|pen|gpu)$' --output-on-failure
```

该示例假定 CMake 能从 SDK 前缀或系统目录找到 SDL3。另有目标 SDK 时可传入 `-DSDL3_DIR=/path/to/lib/cmake/SDL3`。为 Metal 应用构建 SDL3 时，保留视频和 GPU 子系统，可配置 `-DSDL_OPENGL=OFF -DSDL_OPENGLES=OFF`。库构建时编译着色器。安装产物包括静态库、头文件和 CMake 目标。

| 平台 | 默认 GPU | 文字绘制 | 运行条件 |
| --- | --- | --- | --- |
| macOS | Metal | Core Text | 需要 Metal 设备和窗口会话。安装 Vulkan 加载器和驱动后，可给示例传入 `--vulkan`。 |
| iOS 与 iPadOS | Metal | Core Text | 使用 iOS 版 SDL3、SDL 应用入口和按设备要求签名的应用包。 |
| Windows | Vulkan | GDI | 需要 Vulkan 驱动。动态链接时需要配套的 SDL3 运行库。 |
| Android | Vulkan | Android Canvas | 使用 SDLActivity，在应用中包含 [Java 文本适配器](../../android/org/spiderui/TextRenderer.java)。 |
| Linux | Vulkan | FreeType、HarfBuzz、Fontconfig | SDL3 需支持当前的 Wayland 或 X11 视频驱动。Xfce 使用所在会话的显示协议。 |

构建 iOS 版本时使用独立构建目录，传入 `-DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos -DCMAKE_OSX_ARCHITECTURES=arm64`。[示例入口](../../examples/gallery.cpp)在该平台包含 `SDL_main.h`。Linux 可用 `SDL_VIDEO_DRIVER=x11` 或 `SDL_VIDEO_DRIVER=wayland` 指定会话。请求的后端不可用时，设备创建会报告错误。

### Android 文本

用 Android NDK 工具链为相同 ABI 交叉编译 SDL3 和 spiderUI。将安装目录下的 `share/spiderUI/android` 加入应用的 Java 源码目录。若启用代码压缩，保留 `org.spiderui.TextRenderer` 及其公开静态方法。原生代码通过 SDL Activity 加载该类，Android 负责文字整形和字体回退。

### 只提供 Apple2 GPU 家族的模拟器

真机支持更新的 Metal 功能时，模拟器仍可能只报告 Apple2。仅在这类模拟器上使用 [prepare_simulator_sdl.py](../../tools/prepare_simulator_sdl.py)，把未经修改的 SDL 3.4.22 源码复制到新目录。修改后的 Metal 后端接受模拟器的 GPU 家族，首个实例编号为零时使用旧版绘制重载，覆盖本库使用的非索引绘制。该 SDK 与真机和桌面构建分开。

```sh
python3 tools/prepare_simulator_sdl.py "$SDL_SOURCE" build/simulator-source
cmake -S build/simulator-source -B build/simulator-sdl -G Ninja \
  -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphonesimulator \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=16.0 \
  -DCMAKE_BUILD_TYPE=Release -DSDL_STATIC=ON -DSDL_SHARED=OFF -DSDL_TESTS=OFF \
  -DCMAKE_INSTALL_PREFIX="$PWD/build/simulator-sdk"
cmake --build build/simulator-sdl --target install
```

另外选择一个构建目录配置 spiderUI，使用相同的系统、sysroot、架构和最低系统版本，将模拟器 SDK 设为搜索前缀和安装前缀。

## 在其他应用中引用

```cmake
find_package(spiderUI 0.4.0 CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE spiderUI::spiderUI)
```

在调用方的 `CMAKE_PREFIX_PATH` 中提供 SDK 前缀。CMake 还会查找对应的 SDL3 和平台字体依赖。公开接口独立于应用的头文件、源码路径和文档类型。

```cpp
#include <spiderui/window.hpp>

int main() {
    using namespace spiderui;
    Callbacks callbacks;
    callbacks.layout = [](Window& window) {
        auto& scene = window.scene();
        scene.clear();
        scene.put({1, 0, Kind::Panel, {12, 12, 240, 72}});
        Widget button{2, 1, Kind::Button, {12, 14, 216, 44}};
        button.text = "Change theme";
        button.on_event = [](Scene& s, Id, const Event& e) {
            if (e.type == Input::Action)
                s.set_theme(s.theme() == Theme::Dark ? Theme::Light : Theme::Dark);
        };
        scene.put(button);
    };
    return run({}, callbacks);
}
```

## 场景与输入的所有权

在主线程调用 `run` 并修改场景。文件选择完成等回调都回到主线程。耗时工作交给后台执行，主线程可在 `Callbacks::idle` 中取结果。控件处理器解除绑定前，应用需要保证引用的数据仍然有效。窗口关闭后会丢弃尚未分发的文件选择结果。

控件 ID 在场景内唯一。父级 0 代表窗口，坐标使用相对于父级的逻辑点。可见祖先共同裁切子控件。`z` 决定同级控件的层次，`raise` 将控件移到同一层次的最上方。使用 `split` 分配固定长度和按比例分配的剩余空间，在分区中放置单个面板或组合面板。根级模态框优先取得输入。下拉列表显示在场景上方。按钮、滑杆、文本框、键盘焦点和延时提示共用事件分发逻辑。

面板和分组可调用 `scene.set_vertical_scroll(panel, content_height, offset, points_per_step)`，尺寸单位为逻辑点。固定标题放在滚动分组外。重建场景前用 `scene.scroll_y(panel)` 读取偏移，便于恢复原位置。内容超出可见范围时，可以用笔、触摸或鼠标拖动右侧滚动条。打开的下拉列表优先接收滚轮事件，嵌套区域滚到边界后由父级接手。滚动只标记分组可见区域需要重绘，绘制、焦点与命中检测沿用相同的裁切范围。

指针捕获归发起操作的设备和指针所有。画笔和橡皮端事件携带设备实际报告的压力、倾角、旋转、切向压力和按键。适配器在分发前合并同一时刻、同一窗口的采样字段，其他指针不能结束当前接触。宿主命令可调用 `Scene::cancel_capture()` 主动取消接触并保留键盘焦点。应用应在 `Cancel` 和 `Blur` 时丢弃临时编辑。文本框按 UTF-8 码点移动，支持输入法预编辑和全选替换，不提供富文本编辑。

在 macOS 上，窗口在同一轮事件处理中，分别匹配鼠标按下和松开时的 AppKit 坐标。即使点击前没有移动事件，也会使用点击本身的位置。指针标识、按键和连击次数仍由 SDL 提供。没有匹配的原生事件时，沿用 SDL 坐标。

为交互行开启 `Widget::context_menu` 后，右键单击或手指在原地长按会收到 `Input::Context`。把行 ID、事件在当前窗口内的位置、菜单项和操作回调传给 `Scene::context_menu`。每项使用稳定的操作标识。收起菜单且没有选择时保留原数据。

在需要对照颜色的检查面板上，用根级 `Kind::Modal` 并设置 `plain=true`。弹窗会接管输入，背景画面保留原亮度。点击面板外或收到 `Input::Dismiss` 时关闭弹窗。在另一个窗口按下时，场景通知弹窗关闭，当前按下不会在另一个窗口触发作画。

### 直接切换选项

给 `Kind::Dropdown` 设置 `Widget::flip_choices`。鼠标停在收起的控件上时，滚轮或触控板平移会切换当前值。控件会先于外层滚动区接收这次操作。用笔或手指横滑、竖滑都能预览选项。松手后若值有变化，控件会发送一次 `Input::Change`。取消时保留原值。轻点仍可展开列表，展开后拖动列表可滚动浏览。

`Widget::swatches` 按列表位置指定颜色。全透明的色块会显示一条斜线。开启 `swatch_only` 时，收起的控件会隐藏文字。展开列表和辅助功能仍需使用各项名称。自定义弹窗可把锚点、期望尺寸和所在窗口的可见范围传给 [`place_popover`](../../include/spiderui/floating.hpp)。弹窗优先出现在下方，空间不足时可翻到上方，并沿水平方向平移以留在窗口内。

画布设置 `independent_touch` 后，可以先按住该控件，再用笔操作另一块画布。适合需要在作画时持续按住的控件。重排时保留被按住的控件 ID，手指的松开和取消事件与笔的事件分开处理。新增字段改变了 `Widget` 的内存布局，请使用相同的 0.4 版头文件和库重新编译所有调用方。

### 开关与分段控件

每个可见控件各用一个 [Switch](../../include/spiderui/switch.hpp)。调用 `configure(count, selected, style, reduced)`，选中项从零开始编号。`Style::Toggle` 只有两个值，`Style::Segments` 把轨道等分给各个选项。将整条轨道的范围和捕获的事件传给 `input`。拖动时滑块连续预览当前位置。松手或按键切换时，应用返回的下标，再用已接受的选中项配置开关。取消手势时保留原值。

用 `paint` 绘制轨道和滑块，然后绘制文字或图标。光学参数传入空指针时绘制平面滑块。只要 `moving()` 为真，就以单调时钟调用 `advance(now)`。该方法报告变化时标记控件重绘。减少动态效果时会停用按压动画。

### 数位笔输入

[设备查询](../../include/spiderui/tablet.hpp) 返回当前可用的型号名称、厂商和产品编号，以及平台能提供的驱动信息。在输入分发之外调用 `spiderui::connected_tablets()`，打开设备选择器期间可重新查询。用 `TabletModel` 匹配型号，列表下标会随插拔变化。部分平台只通过事件提供数位笔信息，设备列表可以为空。

`Event::pen_vendor` 和 `pen_product` 可能为零。AppKit 提供的 `pen_tablet` 由厂商定义，不能直接当成产品编号。`pen_rotation` 表示设备上报了旋转轴，用来区分角度为零和没有旋转数据。橡皮端按下后，设备类型保持到抬笔。普通侧键和橡皮端信号需分别处理。`input_age_ms` 在时间戳可用时记录从平台事件到分发的时间，不包含平台生成事件之前的处理。

### 恢复主窗口

包含 [placement.hpp](../../include/spiderui/placement.hpp)，将应用持有的 `WindowPlacement` 传给 `run(options, callbacks, placement)`。首次启动可直接使用默认值。正常返回后，若 `valid()` 为真，则保存这份记录。应用可以为不同的个人配置分别记录窗口位置。

窗口宿主记录普通窗口的客户区矩形、显示器工作区、内容缩放比例和最大化状态。矩形使用 [SDL 窗口坐标](https://wiki.libsdl.org/SDL3/README-highdpi)。若屏幕布局变化，宿主会按可用工作区调整窗口。全屏和最小化时保留上次普通窗口的矩形。Wayland 管理窗口位置。隐藏窗口和 UIKit 不更改传入的记录。

在 macOS 上，宿主添加标题工具栏时会保留请求的客户区。若绘制表面在下一次尺寸通知到达前已经改变，宿主会先按照实际取得的 Metal 纹理尺寸重新布局，再显示画面。

### 独立窗口

向 `Window::panel_windows` 传入全部原生面板。每个面板使用唯一的非零 ID，把根控件的 `surface` 设为这个 ID，子控件按窗口内的坐标排列。主窗口的 ID 为 0。用 `Scene::hit(point, surface)` 处理点击，用 `Window::surface_scale` 查询每个逻辑点对应的物理像素数。跨窗口拖动时，`panel_scale` 给出本地逻辑点到主窗口桌面单位的换算比例。保存面板位置时分开记录桌面原点和本地尺寸。

`Callbacks::prepare_panel_frame` 在窗口线程执行，首帧和显示器发生变化时会收到标记。输出设备 RGB 时，先用 `surface_profile` 读取目标配置，转换颜色后将同一份 ICC 数据传给 `set_surface_profile`。默认输出为 sRGB。应用可在绘制变换图像时标记来源 ID，供回调选择对应的颜色变换。`panel_presented` 通知该面板已成功提交画面。请在两个回调之外更改窗口列表。

| 桌面 | 位置与呈现方式 |
| --- | --- |
| macOS | AppKit 在透明 Metal 层下提供背景。磨砂值控制系统材质与透明背景的混合比例，模糊核由系统选择。每块屏幕有独立的像素倍率和颜色配置。 |
| Windows | Vulkan 在屏幕外绘制带透明度的面板。窗口线程把预乘像素提交到分层窗口，桌面效果取决于系统合成器。 |
| X11 | 构建时启用 X11 和 Xext，运行时有合成管理器和 ARGB 视觉类型时支持透明窗口。其他情况下可用不透明面板。 |
| Wayland | 合成器负责窗口位置。给标题区域设置 `Widget::system_drag_handle` 可请求系统拖动窗口。若 Vulkan 设备不能直接呈现到当前窗口，可复制绘制结果交给窗口显示，此时需要从 GPU 读回画面。 |

要验证可见窗口，请在启用测试后构建 `spiderui_presentation`，从构建目录运行 `spiderui_presentation panel`。程序会打开主窗和一个可变尺寸的独立窗，提交画面后自动关闭。无人值守时可使用独立桌面。

## 面板停靠、原生事件和本地化

[DockLayout](../../include/spiderui/dock.hpp)管理分栏节点、标签组和从后到前排列的浮窗根节点。宿主为每个实例分配独立视图 ID，可把多个视图绑定到同一个模型。用 `dock` 添加或移动视图，用 `float_view` 拆出浮窗，再用 `arrange` 根据当前边界计算命中区域。文档叶节点留在主树内，受限尺寸下计算出的显示位置不会改写保存的分栏比例。宿主将 `state()` 与自己的视图设置一起保存，恢复时由 `restore` 在应用前验证新树。

[FloatingLayout](../../include/spiderui/floating.hpp) 分开处理保存的位置、避让位移和挂接关系。每次布局把原始矩形和边缘面板传给 `avoid`。只要 `moving(id)` 为真，就给 `advance(id, seconds)` 传入经过的秒数，用返回值平移原矩形。移除障碍物后，视图会回到原锚点。将已经平移过的矩形作为下一次的原始位置会造成漂移。

向 `drop` 提供候选挂接位置，或用 `reparent` 直接指定父级 ID。父级为零时解除挂接。父级变化时返回 `ParentChange`，应用可据此切换控件内容。会引入环的操作在修改关系之前失败。移除视图时调用 `forget`。

手指可在面板内部或已展开的下拉列表中滚动。`Scene::on_touch_gesture` 接收起始和当前触点，宿主可以消费移动手势来抑制轻点。启用 `prefer_pen` 后笔接触优先。iPad 端接入 Pencil 轻点与挤压、系统文稿选择器、安全区域、辅助功能操作和后台通知。macOS 端提供应用菜单命令与显示器配置数据。菜单上显示的键位只是标签，应用通过键盘回调解析输入。

[Catalog](../../include/spiderui/catalog.hpp)读写 UTF-8 字符串组成的标准 MessagePack 映射，遇到重复键、无效文本或尾随字节时报错。词表持有不可变的字节、引用这些字节的字符串视图表和查询索引，副本共享存储。使用 `find` 或 `entries` 返回的视图时，要保留至少一份词表。

```cpp
#include <spiderui/catalog.hpp>

void begin_loading(spiderui::Translations& text) {
    text.fallback("en");
    text.load("en", "locales/en.msgpack");
    text.load("ja", "locales/ja.msgpack");
    text.select("ja");
}
```

翻译服务由 UI 线程使用。文件读取、校验和索引构建在后台完成。在空闲回调中调用 `poll()`，报告变化时更新控件标签。目标语言加载期间，当前词表仍能使用。`text(key)` 依次查当前词表和回退词表，均未命中时返回键名，结果是独立字符串。用 `failures()` 查看加载失败的文件。已加载的语言可用 `select` 即时切换，无需再次读取文件。

开启测试后构建 `spiderui_catalog_bench`，运行时指定临时目录。程序会在那里写出五份样本，分别报告编码、解码并建索引、从磁盘加载和切换语言的耗时。每份样本的文本值共 1,048,576 字节，键名和 MessagePack 头部另计。合计耗时使用同一次运行的编码时间与解码建索引时间之和。有线程 CPU 时钟的系统还会提供各阶段的线程 CPU 时间，便于与实际经过时间比较。读取文件和切换语言分别计时。

## 绘制与玻璃

```cpp
void refresh_region(spiderui::Scene& scene, spiderui::Id canvas) {
    scene.invalidate(canvas, {12, 16, 84, 32});
}
```

`Scene::paint` 将刷新区域对齐设备像素。渲染器使用裁剪矩形更新保留的颜色纹理，再复制到交换链。玻璃面板依赖采样范围内的背景。多个光学区域相交时，刷新可能扩大至整个窗口。目标纹理新建、缩放变化或提交失败后，需要完整重绘。上传后请将 `Picture` 视为不可变数据。图像变化时发布新图片，或单独绘制发生变化的区域。

光学模型追踪正交光线通过圆弧边缘和平面出射面时的折射。三色折射率依次为 `index - dispersion`、`index`、`index + dispersion`。CPU 将位移和投射能量烘焙成一维纹理。片元着色器沿法线对边缘超采样，从已捕获的背景取色，应用可调磨砂、边缘高光和焦散。发生全反射的通道用边缘反光近似。该局部模型适用于平面背景，反射环境、模糊和焦散均为近似，不追踪任意三维场景。参见[折射与介质菲涅耳反射](https://www.pbr-book.org/4ed/Reflection_Models/Specular_Reflection_and_Transmission)和[材质设计参考](https://developer.apple.com/videos/play/wwdc2025/219/)。

将 `droplet` 与 `Painter::glass_shape` 配合，可绘制吸附到边缘或角落的圆滑轮廓。`Painter::glass_circles` 在相邻圆形之间生成平滑的融合边界。控件可以沿用同一轮廓判断命中。应用控制圆心、半径、吸附量、曲率和过渡时长。`Painter::pixel_bounds` 使非空的小矩形在当前倍率下保持可见。

弧形滑杆可用 `arc_band(center, radius, start, sweep, width)`。角度以弧度计，从 X 轴正向顺时针为正。扫角为零时得到一个圆头，满一周时得到闭合圆环。返回的轮廓可用于 `Painter::shape`、`Painter::glass_shape` 和 `Contour::contains`。每个轮廓可以是一条圆弧或一组圆。0.2 版的轮廓结构有变化，从 0.1 版升级需重新编译使用该库的程序。

macOS 可通过 `WindowOptions::center_title` 居中显示文稿标题。系统仍可读取完整窗口名，进入无边框模式时会移除[原生工具栏](https://developer.apple.com/documentation/appkit/nstoolbar/centereditemidentifiers)。在有焦点的 SDL 窗口中，`Callbacks::claims_shortcut` 告诉 AppKit 哪些 Command 与可打印字符的组合由应用处理。该查询不应改变应用状态。对未绑定的组合返回 false，实际命令由 `Callbacks::key` 执行。原生文本输入保留平台行为。0.3 版更改了这两个结构，升级后需要重新编译使用方。

macOS 启用 `WindowOptions::low_latency` 时使用独立的 Metal 提交线程，在界面确定下一帧内容前取得可绘制表面。窗口线程继续处理输入。后台线程可使用 `Window::waker` 返回的令牌，请求再次调用空闲回调。宿主通过 `Window::on_shutdown` 在视频资源释放前停下依赖这些资源的任务。出错退出也会调用此处理器。处理器须直接返回，不能等待后续事件。iPad 上的 `suppress_metal_hud` 只作用于应用的 Metal 层。

`Window::set_vsync(false)` 请求立即呈现。平台仅支持垂直同步时，可通过返回值和 `Window::vsync()` 确认实际状态。`Offscreen` 复用同一条 GPU 路径，仍需可用的视频驱动。读回图片时会等待 GPU 完成。示例接受 `--capture path.ppm`，可在隐藏窗口绘制并保存一帧。
