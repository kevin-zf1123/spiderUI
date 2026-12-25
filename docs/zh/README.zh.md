# spiderUI

[English](../../README.md) · [公开类型](../../include/spiderui/ui.hpp) · [窗口接口](../../include/spiderui/window.hpp) · [组件示例](../../examples/gallery.cpp) · [BSD 三条款许可证](../../LICENSE)

spiderUI 是 C++20 保留模式控件库。应用持有业务模型，向每个窗口的场景提交绘制命令。SDL3 提供窗口表面、输入和 GPU 访问。由本库负责布局、事件分发、控件绘制、玻璃光学和窗口内的 GPU 资源。

## 构建库与组件示例

需要 CMake 3.25 或以上版本、C++20 编译器、为目标平台构建且启用 GPU 子系统的 SDL3 3.4，以及构建机上的 glslang。也可以在 `SPIDERUI_SPIRV_DIR` 放好 `ui.vert.spv`、`ui.frag.spv` 和 `paint.frag.spv`，跳过本地着色器编译。Apple 平台另需构建机上的 `spirv-cross`。Linux 和 FreeBSD 构建依赖 pkg-config、FreeType、HarfBuzz 和 Fontconfig。请安装界面所用文字的字体。

```sh
cmake -S . -B build/mac -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_PREFIX_PATH="$PWD/build/sdk" \
  -DCMAKE_INSTALL_PREFIX="$PWD/build/sdk" \
  -DSPIDERUI_EXAMPLES=ON -DSPIDERUI_TESTS=ON
cmake --build build/mac --target install
build/mac/spiderui_gallery
ctest --test-dir build/mac -R '^spiderui_(scene|dock|floating|switch|placement|catalog|optics|pen|gpu|fixed_text)$' --output-on-failure
```

该示例假定 CMake 能从 SDK 前缀或系统目录找到 SDL3。另有目标 SDK 时可传入 `-DSDL3_DIR=/path/to/lib/cmake/SDL3`。为 Metal 应用构建 SDL3 时，保留视频和 GPU 子系统，可配置 `-DSDL_OPENGL=OFF -DSDL_OPENGLES=OFF`。库构建时编译着色器。安装产物包括静态库、头文件和 CMake 目标。

| 平台 | 默认 GPU | 文字绘制 | 运行条件 |
| --- | --- | --- | --- |
| macOS | Metal | Core Text | 需要 Metal 设备和窗口会话。安装 Vulkan 加载器和驱动后，可给示例传入 `--vulkan`。 |
| iOS 与 iPadOS | Metal | Core Text | 使用 iOS 版 SDL3、SDL 应用入口和按设备要求签名的应用包。 |
| Windows | Vulkan | GDI | 需要 Vulkan 驱动。动态链接时需要配套的 SDL3 运行库。 |
| Android | Vulkan | Android Canvas | 使用 SDLActivity，在应用中包含 [Java 文本适配器](../../android/org/spiderui/TextRenderer.java)。 |
| Linux、FreeBSD | Vulkan | FreeType、HarfBuzz、Fontconfig | SDL3 需支持当前的 Wayland 或 X11 视频驱动。Xfce 使用所在会话的显示协议。 |

构建 iOS 版本时使用独立构建目录，传入 `-DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos -DCMAKE_OSX_ARCHITECTURES=arm64`。[示例入口](../../examples/gallery.cpp)在该平台包含 `SDL_main.h`。Linux 和 FreeBSD 可用 `SDL_VIDEO_DRIVER=x11` 或 `SDL_VIDEO_DRIVER=wayland` 指定会话。请求的后端不可用时，设备创建会报告错误。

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
find_package(spiderUI 0.8.0 CONFIG REQUIRED)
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

在主线程调用 `run` 并修改场景。窗口回调和文件选择完成回调在主线程执行。可选的 `Frame::on_submit` 计时回调在提交 GPU 命令的线程执行。耗时工作交给后台执行，主线程可在 `Callbacks::idle` 中取结果。控件处理器解除绑定前，应用需要保证引用的数据仍然有效。窗口关闭后会丢弃尚未分发的文件选择结果。

用 `Callbacks::next_tick` 给事件循环提供基于单调时钟的播放或动画截止时刻。空闲时返回 `time_point::max()`。提前到达的输入仍可触发空闲回调。

控件 ID 在场景内唯一。父级 0 代表窗口，坐标使用相对于父级的逻辑点。可见祖先共同裁切子控件。`z` 决定同级控件的层次，`raise` 将控件移到同一层次的最上方。使用 `split` 分配固定长度和按比例分配的剩余空间，在分区中放置单个面板或组合面板。根级模态框优先取得输入。下拉列表显示在场景上方。按钮、滑杆、文本框、键盘焦点和延时提示共用事件分发逻辑。

根级画布可在相邻面板下继续绘制。用窗口内坐标设置 `Widget::paint_extent`。命中检测、子控件布局和辅助功能仍使用控件本身的边界。对自行绘制光标和笔迹的画布，可开启 `Widget::local_contact_damage`，由应用在悬停、焦点和指针状态变化时指定刷新范围。使用控件内坐标时调用 `Scene::invalidate(id, local)`，使用窗口内坐标时调用 `Scene::invalidate_surface(surface, region)`。刷新范围需覆盖光标的新旧位置。

面板和分组可调用 `scene.set_vertical_scroll(panel, content_height, offset, points_per_step)`，尺寸单位为逻辑点。固定标题放在滚动分组外。重建场景前用 `scene.scroll_y(panel)` 读取偏移，便于恢复原位置。内容超出可见范围时，可以用笔、触摸或鼠标拖动右侧滚动条。打开的下拉列表优先接收滚轮事件，嵌套区域滚到边界后由父级接手。滚动只标记分组可见区域需要重绘，绘制、焦点与命中检测沿用相同的裁切范围。

指针捕获归发起操作的设备和指针所有。画笔和橡皮端事件携带设备实际报告的压力、倾角、旋转、切向压力和按键。适配器在分发前合并同一时刻、同一窗口的采样字段，其他指针不能结束当前接触。宿主命令可调用 `Scene::cancel_capture()` 主动取消接触并保留键盘焦点。应用应在 `Cancel` 和 `Blur` 时丢弃临时编辑。文本框按 UTF-8 码点移动，支持输入法预编辑和全选替换，不提供富文本编辑。

列表开始拖动排序时，可调用 `scene.transfer_drag(viewport)`。接管者必须是可见、已启用并设有事件处理函数的上层分组、面板或画布。接管成功后，后续移动和最终的松开或取消都发给它，保留原来的设备和指针标识。被拖动的项目可以滚出可见范围。交接会停止长按检测，保留键盘焦点。交接失败时原捕获保持不变。

在 macOS 上，窗口在同一轮事件处理中，分别匹配鼠标按下和松开时的 AppKit 坐标。即使点击前没有移动事件，也会使用点击本身的位置。指针标识、按键和连击次数仍由 SDL 提供。没有匹配的原生事件时，沿用 SDL 坐标。

在 macOS 上，已接入 AppKit 监听器的窗口由它处理笔输入。SDL 再次上报同一次落笔时，窗口不会重复捕获指针。用笔点回应用时，即使系统没有报告鼠标按下，从落笔到抬笔也只激活窗口。用键盘切回应用后，下一笔可直接操作。数位板若以普通鼠标左键松开事件结束一笔，且没有对应的鼠标按下事件，适配器会在只有一个笔尖按下时，以最后的笔尖位置结束接触。

在 iPadOS 和 Android 上，窗口最小化或应用切入后台时，窗口会清空待处理的笔点，取消已捕获的接触。即使系统选择器打断手势时没有发送抬笔事件，下一次落笔或触摸也可以开始新手势。

滚轮和平移采用 AppKit 送达的带符号增量。系统工具已经调整方向时，应用直接使用收到的增量。

为交互行开启 `Widget::context_menu` 后，右键单击或手指在原地长按会收到 `Input::Context`。把行 ID、事件在当前窗口内的位置、菜单项和操作回调传给 `Scene::context_menu`。每项使用稳定的操作标识。收起菜单且没有选择时保留原数据。

用 `MenuItem::children` 指定子菜单。子菜单在当前列旁边展开，靠近窗口边缘时可换到另一侧。移回上一级后恢复该列的选中项和滚动位置。调整尺寸后调用 `Scene::set_popup_area(area, surface)`，可让下拉列表和各级菜单避开系统遮挡区域。每次改变尺寸都会将允许区域重置为整个视口。改变允许区域时，当前窗口中已打开的列表会关闭。

在需要对照颜色的检查面板上，用根级 `Kind::Modal` 并设置 `plain=true`。弹窗会接管输入，背景画面保留原亮度。点击面板外或收到 `Input::Dismiss` 时关闭弹窗。在另一个窗口按下时，场景通知弹窗关闭，当前按下不会在另一个窗口触发作画。

### 直接切换选项

给 `Kind::Dropdown` 设置 `Widget::flip_choices`。从收起的控件上开始滚动滚轮或平移触控板，可切换当前值。如果面板已经开始滚动，控件移到指针下方时仍继续滚动面板。间隔超过 280 毫秒后重新判断。用笔或手指横滑、竖滑都能预览选项。面板拖动可用 `drag_threshold(device)` 判断起拖距离。鼠标从按下位置移动超过 5 个逻辑点、手指超过 7 个、笔尖或橡皮端超过 9 个时才开始拖动。松手后若值有变化，控件会发送一次 `Input::Change`。取消时保留原值。轻点仍可展开列表，展开后拖动列表可滚动浏览。

`Widget::swatches` 按列表位置指定颜色。全透明的色块会显示一条斜线。开启 `swatch_only` 时，收起的控件会隐藏文字。展开列表和辅助功能仍需使用各项名称。自定义弹窗可把锚点、期望尺寸和所在窗口的可见范围传给 [`place_popover`](../../include/spiderui/floating.hpp)。弹窗优先出现在下方，空间不足时可翻到上方，并沿水平方向平移以留在窗口内。

可用 `swatch_color_space` 单独标记色块的颜色空间，标签和边框沿用界面颜色。

画布设置 `independent_touch` 后，可以先按住该控件，再用笔操作另一块画布。适合需要在作画时持续按住的控件。重排时保留被按住的控件 ID，手指的松开和取消事件与笔的事件分开处理。画布在按下时就接管拖动操作的场合，如拖动播放头，可以调用 `Scene::claim_drag()` 清除待触发的滚动和长按。已经开始的滚动仍由原控件处理。

### 开关与分段控件

每个可见控件各用一个 [Switch](../../include/spiderui/switch.hpp)。调用 `configure(count, selected, style, reduced)`，选中项从零开始编号。`Style::Toggle` 只有两个值，`Style::Segments` 把轨道等分给各个选项。将整条轨道的范围和捕获的事件传给 `input`。拖动时滑块连续预览当前位置。松手或按键切换时，应用返回的下标，再用已接受的选中项配置开关。取消手势时保留原值。

用 `paint` 绘制轨道和滑块，然后绘制文字或图标。光学参数传入空指针时绘制平面滑块。只要 `moving()` 为真，就以单调时钟调用 `advance(now)`。该方法报告变化时标记控件重绘。按住时滑块会变宽、增高，松开后收回。两次刷新之间完成的轻点也能短暂显示按压效果。开启「减少动态效果」可取消这段动画。

### 数位笔输入

[设备查询](../../include/spiderui/tablet.hpp) 返回当前可用的型号名称、厂商和产品编号，以及平台能提供的驱动信息。在输入分发之外调用 `spiderui::connected_tablets()`，打开设备选择器期间可重新查询。用 `TabletModel` 匹配型号，列表下标会随插拔变化。部分平台只通过事件提供数位笔信息，设备列表可以为空。

`Event::pen_vendor` 和 `pen_product` 可能为零。AppKit 提供的 `pen_tablet` 由厂商定义，不能直接当成产品编号。`pen_rotation` 表示设备上报了旋转轴，用来区分角度为零和没有旋转数据。橡皮端按下后，设备类型保持到抬笔。普通侧键和橡皮端信号需分别处理。`input_age_ms` 在时间戳可用时记录从平台事件到分发的时间，不包含平台生成事件之前的处理。

移动端 SDL 适配器可在每批笔点前发送计数。在一次接触期间分别累加 `Event::pen_samples` 和 `pen_batches`，可区分笔点频率和系统回调频率。采样总数包括位置与各轴都没变的点。单个事件计数为零可能表示同一批的计数已经随前一个事件送达。后端未提供批次信息时，两个总数均为零。

笔尖或橡皮端按下和抬起时，控件可以读取 `Event::clicks`。若平台未提供点击次数，场景会识别同一指针在同一窗口、同一控件上的两次轻点。第一次轻点可在 400 毫秒内偏移 9 个逻辑单位。第二次按下需在上次抬起后 450 毫秒内，距第一次按下不超过 13 个逻辑单位。两次轻点之间的悬停移动不计为拖动。取消或失去焦点会清除待识别的轻点。

### 恢复主窗口

包含 [placement.hpp](../../include/spiderui/placement.hpp)，将应用持有的 `WindowPlacement` 传给 `run(options, callbacks, placement)`。首次启动可直接使用默认值。正常返回后，若 `valid()` 为真，则保存这份记录。应用可以为不同的个人配置分别记录窗口位置。

窗口宿主记录普通窗口的客户区矩形、显示器工作区、内容缩放比例和最大化状态。矩形使用 [SDL 窗口坐标](https://wiki.libsdl.org/SDL3/README-highdpi)。若屏幕布局变化，宿主会按可用工作区调整窗口。全屏和最小化时保留上次普通窗口的矩形。Wayland 管理窗口位置。隐藏窗口和 UIKit 不更改传入的记录。

在 macOS 上，宿主添加标题工具栏时会保留请求的客户区。若绘制表面在下一次尺寸通知到达前已经改变，宿主会先按照实际取得的 Metal 纹理尺寸重新布局，再显示画面。

桌面端设置 `WindowOptions::client_frame` 后，客户区延伸到窗口边缘。顶部 36 点放置居中的标题和窗口按钮。macOS 由 AppKit 绘制四角和窗口阴影。透明标题区域允许画面铺满窗口，并把顶部的指针事件交给场景。宿主隐藏系统标题和按钮，退出全屏时恢复全尺寸内容视图。请在 `Window::safe_area()` 内排布交互面板，背景可以绘制到整个视口。玻璃标题在深色主题下整行用白字，浅色主题下整行用黑字。移动画面时字色保持不变。窗口按钮始终显示在 macOS 左上角或其他平台右上角，全屏时也会保留。

在标题行避开按钮和缩放边缘即可拖动窗口，双击可最大化或还原。单击绿灯切换全屏，按住 macOS 的 Option 或其他桌面系统的 Alt 再点绿灯，可最大化或还原。Windows 从左至右依次为绿、黄、红。关闭按钮会调用 `Callbacks::close_requested`。若平台无法安装命中检测，宿主将请求使用原生边框。

宿主在场景上方绘制自定义内容时，可以将其取样矩形传给 `Scene::paint` 的第四个参数。局部更新与该区域相交时，会重绘整个取样区域。区域外的局部更新仍按原范围重绘。

移动、缩放或更换显示器后，宿主会让标题和窗口按钮保持在桌面可用范围内。Wayland 下由桌面合成器移动窗口。要支持双击标题，SDL 适配层需在每次开始拖动时发出 `SDL_EVENT_WINDOW_HIT_TEST`，并用 `data1` 和 `data2` 传递按下坐标。

原生窗口调整尺寸时，系统可能接管事件循环。应用可提供 `Callbacks::live_resize` 实时重排。在一次事件轮询内，宿主可能在 `layout` 后调用该回调，请只处理布局与绘制。UIKit 上可用 `Window::hold_rotation_frame(true)` 在旋转过程中以原比例保留上一帧，文稿变换仍由应用决定。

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

[FloatingLayout](../../include/spiderui/floating.hpp) 分开保存原始位置、临时位移和挂接关系。用 `arrange(viewport, windows, gap)` 统一排列浮窗和浮球。先列出固定的边缘面板，再按从前到后的顺序列出 `DockEdge::Tab` 浮窗，把新展开的浮窗放在其他浮窗前。后面的控件会避让已排好的矩形。返回值给出最终位置。如果空间不足，部分控件仍可能重叠。只需移动一个控件时可使用 `avoid`。

每次布局都从保存的矩形计算。只要 `moving(id)` 为真，就把经过的秒数传给 `advance(id, seconds)`，用返回值平移原始矩形。移除障碍物后，控件回到原锚点。将已经平移过的矩形作为下一次的原始位置会造成漂移。

向 `drop` 提供候选挂接位置，或用 `reparent` 直接指定父级 ID。父级为零时解除挂接。父级变化时返回 `ParentChange`，应用可据此切换控件内容。会引入环的操作在修改关系之前失败。移除视图时调用 `forget`。

手指可在面板内部或已展开的下拉列表中滚动。`Scene::on_touch_gesture` 接收起始和当前触点，宿主可以消费移动手势来抑制轻点。启用 `prefer_pen` 后笔接触优先。iPad 端接入 Pencil 轻点与挤压、系统文稿选择器、安全区域、辅助功能操作和后台通知。macOS 端提供应用菜单命令与显示器配置数据。菜单上显示的键位只是标签，应用通过键盘回调解析输入。

用 `TouchGesture::surface` 确定两组触点所在的窗口。在 `Callbacks::drop_at` 中检查 `DroppedFile::phase`。收到 `Hover` 时定位插入预览，收到 `Leave` 时清除预览，收到 `File` 时读取路径。同一批的 `count` 个文件按来源顺序送达，`index` 从零开始。仅支持单个文件的控件可在读取前拒绝整批。UIKit 会在用户松手时记录 `accepted_at`，弹窗可借此忽略上一次打开时拖入、关闭后才送达的文件。空路径表示该项无法读取。

`Window::open_files` 返回选中的文件。在 UIKit 上，`Window::open_photos` 的第二个参数传 `false` 时限选一张照片。空列表表示取消。异步读取过程中保留每个临时文件的持有令牌，保存长期引用前先复制内容。UIKit 将原生文本框挂在窗口上，统一接收硬件键盘和屏幕键盘输入。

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
#include <spiderui/ui.hpp>

void refresh_region(spiderui::Scene& scene, spiderui::Id canvas) {
    scene.invalidate(canvas, {12, 16, 84, 32});
}
```

`Scene::paint` 将刷新区域对齐设备像素。渲染器只更新保留纹理中受影响的矩形，再把结果复制到交换链。玻璃面板依赖采样范围内的背景，刷新会沿绘制顺序传递到受影响的面板。目标纹理新建、缩放变化或提交失败后，需要完整重绘。上传后请将 `Picture` 视为不可变数据。图像变化时发布新图片，或单独绘制发生变化的区域。

用 `Scene::set_glass_tint` 设定面板颜色和不透明度，传入 `std::nullopt` 恢复场景主题。`Painter::paper` 可绘制弯曲纸页，折叠位置、弯曲半径和偏斜量均以页高为基准。`PaperFace::Front` 为正面，`Through` 为正面可透出的内容，`Back` 为背面。

### 二级玻璃与文字

用场景色调绘制外层面板。控件有独立的不透明度，面板接近全透明时仍能区分开关状态。控件与面板共用背景和刷新范围的传播规则。

```cpp
#include <spiderui/ui.hpp>

void set_material(spiderui::Scene& scene) {
    spiderui::Glass optics;
    optics.control_blur = 2.5f;
    optics.control_opacity = .48f;
    scene.set_glass(optics);
    scene.set_glass_tint(spiderui::Color::rgb(0x202835, .31f));
}
```

在面板上启用 `Widget::control_glass`，或在自定义绘制中调用 `Painter::control`。`Painter::capsule` 使用外层材质。未设置场景色调时，两者都使用调用方指定的填充色。二级玻璃在 `frost` 上叠加 `control_blur` 个逻辑点。额外模糊范围为 0–24 点，不透明度为 0–1。填充色的透明通道为 `a`、控件不透明度为 `p` 时，合成用的透明通道为 `a*p`。选中项可保留调用方的 RGB，并用 `a*(p + 0.8*(1-p))` 计算透明通道，让强调色在相同模糊量下仍容易辨认。

要让标签和按钮跟随窗口标题的字色，设置 `Widget::monochrome_ink`。场景在绘制时按当前主题取 `caption_ink(theme)`，保留控件启用或禁用时的透明度。该设置优先于 `adaptive_ink`。

需要让文字根据局部图像亮度调整时，使用 `Painter::contrast_text`。图标可用 `contrast_ink`。绘制器先排完整行字，按没有笔画的空列划分区段。每段在先前绘制的矩形、玻璃和主存图像上采样 25 个位置，比较黑白文字在局部平均底色上的对比度。相邻同色段合并后直接裁切整行字，连字保持完整。背景明暗差异大或输入仅驻留在 GPU 时，额外绘制一像素的反色描边。这种估计省去显存读回，与实际折射结果可能有出入。每个线程最多缓存 96 组区段。超过 1536 字节的文字按整行决定颜色。

### 在显示设备上计算图像

```text
主存 RGBA8 图像 ─┬─ 源图 ─┐
                ├─ 底图 ─┼─ ImageStep → 临时槽 → 最后一步 → Picture
                └─ 蒙版 ─┘                              ├─ 图像绘制
                                                       └─ 玻璃采样
```

`Image(ImagePlan)` 接管输入图像、参数和回退函数。宿主须保证 `ImageKernel` 对象与编译好的程序在计算计划及其引用的所有提交结束前一直有效。调用应用内置的程序，文件只提供该程序的参数。禁止从图像加载可执行代码。

```cpp
#include <spiderui/ui.hpp>
#include <utility>

spiderui::Picture one_pass(spiderui::Picture source,
                            const spiderui::ImageKernel& kernel,
                            std::vector<std::uint32_t> uniforms) {
    spiderui::ImagePlan plan;
    plan.inputs.push_back(std::move(source));
    plan.steps.push_back({&kernel, 0, 0, 0, 1, std::move(uniforms)});
    return std::make_shared<const spiderui::Image>(std::move(plan));
}
```

示例将同一张图绑定到三个采样器，适用于忽略底图和蒙版的程序。SDL GPU 与 Metal 都按源图、底图、蒙版的顺序绑定采样器，另有一个只写的 RGBA8 目标和一个参数块。参数由 4–1024 个 32 位字组成，字数须为 4 的倍数。12 个槽中，前 1–11 个存放同尺寸的不可变输入。第 0 槽允许放置由主存图像计算出的前缀。编辑期间保留这张图像即可复用它在设备端的结果。其他槽的输入须来自主存。每步读取就绪的槽，蒙版从输入中选，输出写入独立的临时槽。临时槽在最后一次读取后可以复用。计划允许 1–1024 步。输入不兼容或槽使用非法时，构造函数抛出 `std::invalid_argument`。

渲染器把最后一步的输出留在设备纹理中，主存 `rgba` 数组为空。参数变化时应发布新的不可变图像。后端无法创建程序时，在提交线程调用 `ImagePlan::fallback` 填满 RGBA8 缓冲区。没有回退函数时会报错。回调应持有所需数据。`Offscreen::submit` 提交一帧，`wait_idle` 等待执行结束，`render` 还会读回像素。测量单帧延迟时需计入等待时间。

### 色彩与光学

要在图像或乘算绘制时变换显示颜色，将 `Draw::color_cube` 设为不可变的 RGBA8 查找表图像。按蓝色值放置 N 个正方形切片，每行八个，每个切片横轴为红色，纵轴为绿色。整图宽 `8*N`，高 `N*ceil(N/8)`，N 至少为 2。渲染器对 RGB 做三维插值，透明度取自原图。变换改变时传入新表。`Contour`、`Draw`、`Widget`、`Callbacks`、`TouchGesture` 或 `DroppedFile` 的布局改动后，请重新编译调用方和着色器。

用 `Glass::tension` 控制玻璃边缘形状，0 对应圆弧，1 对应隆起的弯月面。CPU 追踪正交光线穿过曲面和平面出射面的过程，按距边缘的深度把位移和能量写入 `OpticalProfile`。第一行保存红、绿、蓝三条光线的位移和能量，后续各行最多保存四条额外光线的位移。请用 `rows` 和 `columns()` 读取纹理尺寸。全反射区域以边缘反光近似。参见[折射与介质菲涅耳反射](https://www.pbr-book.org/4ed/Reflection_Models/Specular_Reflection_and_Transmission)。

`Glass::samples` 决定沿边缘法线的空间采样次数。`Glass::wavelengths` 单独控制日光积分，默认 3 个波段，也可选 5 或 15 个波段。片元着色器在线性 RGB 空间中对三个通道共有的白光分量按 D65 加权积分，剩余颜色沿各自通道的光线采样。CIELCh 色相和彩度调节色散位移。更多波段可以细化高反差边缘的色带，也会增加采样量。[权重生成程序](../../tools/daylight.py)使用 [CIE D65](https://www.cie.co.at/datatable/cie-standard-illuminant-d65) 和 [CIE 1931 2° 标准观察者](https://cie.co.at/datatable/cie-1931-colour-matching-functions-2-degree-observer)数据。

如果一幅采用仿射变换和线性采样的图像覆盖整块玻璃，且下方底色均匀，渲染器会把折射坐标反变换到原图。平坦的画纸阴影可并入底色。处理大图时，磨砂滤镜只计算玻璃覆盖的原图区域和模糊所需的邻近像素，并在周围留出少量余量，便于小幅平移时复用。缓存不足时按需计算额外区域。若有图层遮挡、原图被裁切或滤镜采样范围超过输出表面，则采样按绘制顺序合成的背景。矢量内容使用已栅格化的结果，可见细节受原图分辨率限制。

将 `droplet` 与 `Painter::glass_shape` 配合，可绘制吸附到边缘或角落的圆滑轮廓。`Painter::glass_circles` 在相邻圆形之间生成平滑的融合边界。控件可以沿用同一轮廓判断命中。应用控制圆心、半径、吸附量、曲率和过渡时长。`Painter::pixel_bounds` 使非空的小矩形在当前倍率下保持可见。

### 让液滴沿边缘铺开

轮廓只有一个圆形主体且 `walls` 非空时，可以设置 `Contour::contact`。示例中的液滴接上顶边，右侧受到挤压。将同一份轮廓用于 `Painter::glass_shape` 和 `Contour::contains`，控件采用 `bounds()` 给出的范围，确保两端逐渐变细的部分也能点击。

```cpp
#include <spiderui/ui.hpp>

spiderui::Contour contact_shape() {
    auto c = spiderui::droplet({150, 42}, 36, {0, 0, 320, 220}, {0, -20}, 0);
    c.contact = spiderui::LiquidContact{{0, 38}, {.2f, 0}};
    return c;
}
```

第一对数值分别控制液滴在最近的竖边和横边铺开的程度，单位为逻辑点。同时设置两个值可接上角落的两条边。压缩向量指向障碍物，长度为挤压比例，取值 0 到 0.5。接触面压扁时，两侧会鼓起。宿主可以让向量逐渐回到零，保留原始半径。[界面连续动效控制方案](design/control-system.zh.md)讨论如何驱动这类属性。

弧形滑杆可用 `arc_band(center, radius, start, sweep, width)`。角度以弧度计，从 X 轴正向顺时针为正。扫角为零时得到一个圆头，满一周时得到闭合圆环。返回的轮廓可用于 `Painter::shape`、`Painter::glass_shape` 和 `Contour::contains`。每个轮廓可以是一条圆弧或一组圆。

macOS 可通过 `WindowOptions::center_title` 居中显示文稿标题。系统仍可读取完整窗口名，进入无边框模式时会移除[原生工具栏](https://developer.apple.com/documentation/appkit/nstoolbar/centereditemidentifiers)。在有焦点的 SDL 窗口中，`Callbacks::claims_shortcut` 告诉 AppKit 哪些 Command 与可打印字符的组合由应用处理。该查询不应改变应用状态。对未绑定的组合返回 false，实际命令由 `Callbacks::key` 执行。原生文本输入保留平台行为。

在 macOS 和 UIKit 上启用 `WindowOptions::low_latency` 后，Metal 使用独立线程提交命令，另一个线程负责获取可绘制表面。用笔接触时，编码器可在等待期间更新保留纹理，取得可绘制表面后再复制最新画面。在 `Callbacks::prepare_frame` 内设置 `Frame::on_submit` 可测量主场景的提交时间。回调应简短，并使用线程安全的状态。提交和实际显示可能相隔一个或多个刷新周期。

应用和交换 spiderUI 对象的所有库都需使用同一套头文件重新编译。调用双方的窗口接口和事件、控件、帧的内存布局必须一致。

窗口线程继续处理输入。后台线程可使用 `Window::waker` 返回的令牌，请求再次调用空闲回调。宿主通过 `Window::on_shutdown` 在视频资源释放前停下依赖这些资源的任务。出错退出也会调用此处理器。处理器须直接返回，不能等待后续事件。iPad 上的 `suppress_metal_hud` 只作用于应用的 Metal 层。

`Window::set_vsync(false)` 请求立即呈现。平台仅支持垂直同步时，可通过返回值和 `Window::vsync()` 确认实际状态。`Offscreen` 复用同一条 GPU 路径，仍需可用的视频驱动。读回图片时会等待 GPU 完成。示例接受 `--capture path.ppm`，可在隐藏窗口绘制并保存一帧。

启用测试后构建 `spiderui_compositor_bench`。运行 `spiderui_compositor_bench 320 1 native 3` 可在 macOS 上测量原生 Metal 路径。Vulkan 机器可将第三个参数换成 `default` 或 `low-power`。四个参数分别为采样帧数、像素倍率（1 或 2）、后端选择和日光波段数。末尾加 `passes` 可比较不同效果的开销，并对比平移 3840 × 2160 画稿时，显示和隐藏八个磨砂面板的耗时。

正常绘制允许 CPU 在 GPU 执行期间继续工作。基准程序为了逐帧计时，每次提交后都会等待完成。使用 SDL GPU 后端时，第五个参数可传入 `queued`，每提交四帧等待一次。`Group/frm` 给出每组内的平均单帧耗时。检查单帧延迟时请使用逐帧等待模式。`Scene` 是场景绘制指令生成时间，`Submit` 是调用方提交时间，`Complete` 包含场景、提交和等待。只有原生 Metal 路径单独报告 GPU 执行时间。
