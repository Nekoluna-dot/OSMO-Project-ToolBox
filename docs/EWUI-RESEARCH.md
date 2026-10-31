# DJI EWUI 深度研究 —— Osmo Action 5 Pro 后屏 GUI

> 研究对象：`/usr/bin/dji_gui_on_disp0`（后屏，60,017,600 B，sha256 `b790d976…d5cf26`，2026-06-27 构建）
> 与 `/usr/bin/dji_gui_on_disp1`（前屏，54,324,160 B，`a19527ed…`）
> 设备：AC204 / qcs8550 / aarch64 / glibc 2.35 / root adb
> 方法：静态解析 ELF（dynsym、.data.rel.ro、重定位）+ 定点反汇编（capstone, AArch64）+ 设备端只读运行时取证（对象树 dump、DRM 抓帧）
> 结论只对上述指纹成立；换固件必须重测。文末给出可复跑工具。

---

## 0. 结论摘要

1. **EWUI 不是库，是三层拼起来的东西**：Embedded Wizard 11.00 的运行时引擎（`libewrte_gfx_soft_ttfe.11.00.so`，592 个 `Ew*` 导出）+ **静态编译进应用**的 Mosaic 框架/业务类（`dji_gui` 里 1,276 个 `__vmt_*`、33,566 个函数）+ DJI 平台层（`libewplatform_unity.so`，DUSS/cJSON/线程/输入）。
2. **1,263 个类带统一 vtable 头**：魔数 `'SALC'`、`+0x08` 类名、`+0x10` 父类 vtable、`+0x20` 实例字节数、`+0x40` 起 33 个固定槽位的虚方法表。`EwCastObject` 就是沿 `+0x10` 上溯比较，`EwClassOf` 就是读 `[obj]`。
3. **对象大小写在 vtable 里**，因此任何实例的合法边界都可离线得知（`vtable+0x20`）；反过来，`+0x24` 是基类大小，构成"每层类新增字段"的分界。实测对象大小与已知字段偏移完全吻合（Group 0xa8、Root 0x4b0、OsmoApp 0x4ce0、CameraSettingPage 0x2868、ListItem 0x2320）。
4. **GUI 线程模型是单线程 + 显式锁**：`EwGuiRegisterUserEvent` 把回调塞进 GUI service 上下文的 `+0x70/+0x78/+0x80`；`EwLockObject` 不是互斥量，而是把对象挂进"更新期间不可销毁"链表的 0x18 字节点。
5. **框架把"逻辑"和"视图"分离得很干净**：`Core::Group` 提供 Add/Remove/Restack/FindViewAtPosition/DispatchEvent 等 33 个槽，DJI 的 1,200 多个页面/控件全部是它的子类，业务状态放在各自的类字段里（页面对象可达 0x4c030 字节）。
6. **一切可扩展点都在插件层**：`/etc/disp0_plugins_config.json` 的四个 creator（image_loader / lpc_proxy / wireless_mic / virtual_key）是官方给的入口；EW 侧没有"公开 API 文档"，但 ABI 稳定到可以写探针插件、往原生设置列表注入条目、甚至合成触摸。
7. **显示是纯软件光栅**：RTE 的 GFX soft + FreeType 输出 AR24 到 KMS plane（pitch 1792 = 448×4，可见区 400×712），双缓冲 + retire 时间可只读观测；GUI 图层与视频预览是不同 plane。

---

## 1. 组件拓扑

```
┌──────────────────────────────────────────────────────────────────────┐
│ dji_gui_on_disp0  (EW Application + Mosaic + DJI 业务, 60 MB)        │
│  ├─ EW 生成的页面类 / 控件类（1,263 个带 vtable 的类）               │
│  ├─ Core::* / Views::* / Widgets::* / Graphics::* / Effects::*       │
│  │   （Mosaic 框架，静态链入，导出 __vmt_ 与 *__Init/__Done）        │
│  └─ DJI 业务命名空间：CameraCtrl / Device* / Liveview / Playback /   │
│      GlobalPop / FactoryTest / Archway / DjiWebView2 / MetaData …    │
└───────────────┬───────────────────────────────┬──────────────────────┘
                │ Ew* / XObject__* 导入          │ EwBsp* 回调
                ▼                               ▼
┌───────────────────────────────┐   ┌──────────────────────────────────┐
│ libewrte_gfx_soft_ttfe.11.00  │   │ libewplatform_unity.so (159 KB)  │
│ EW Runtime Engine 11.00       │   │ DUSS 消息/IPC、cJSON、线程、     │
│ 592 个 Ew* 导出：             │   │ epoll/inotify/uinput、日志、     │
│  对象/字符串/位图/图形/Bidi/  │   │ profiler；EW 符号仅少量          │
│  任务/观察者/Viewport/显示    │   └──────────────────────────────────┘
└───────────────────────────────┘
                │ EwBspDisplayCommitBuffer
                ▼
        /dev/dri/card0  KMS plane（AR24）→ 后屏 712×400
```

**版本证据**：库名直接带 `11.00`（`libewrte_gfx_soft_ttfe.11.00.so`、`libewnativelog.11.00.so`），同时存在旧后端 `libewrte_gfx_soft.9.30.so`（292 KB，本应用未链接）。`dji_gui` 的 DT_NEEDED 列表里两者不同时出现，说明 11.00 是当前链路。

**静态 vs 动态边界（实测）**：

| 符号 | 定义位置 | 证据 |
|---|---|---|
| `EwCastObject` / `EwNewObjectIndirect` / `EwLockObject` / `EwGetTicks` / `EwUpdateCycle` | RTE（`st_value=0` in dji_gui，导入） | dji_gui dynsym 中值为 0；RTE dynsym 中均有定义 |
| `XObject__Init` | RTE | `CoreView__Init` 经 PLT→GOT→`XObject__Init` |
| `CoreGroup__Init` / `CoreGroup_Add` / `CoreRoot_DriveMultiTouchHitting` | dji_gui（导出） | 有 st_value，且 vtable 槽直接指向它们 |
| `__vmt_*`（1,276 个） | dji_gui `.data.rel.ro` | 与 `EwNewObjectIndirect` 的 magic 校验一致 |
| `EwBspDisplayCommitBuffer` | RTE 的 dynsym 可见（BSP 边界符号，具体实现侧按链接方式而定） | 软后端的提交入口 |

`dji_gui` 的 dynsym 规模：**42,968 条**，其中函数 33,566、对象 9,381、`__vmt_*` 1,276。这是"EW 生成代码把整个 Mosaic 一起编进去"的典型形态。

---

## 2. 类模型

### 2.1 规模与命名空间

`__vmt_` 符号 1,276 个，其中 **1,263 个能在 `.data.rel.ro` 里找到魔数**（其余是别名/未实例化/接口）。按命名空间统计：

| 命名空间 | 类数 | 说明 |
|---|---:|---|
| `CameraCtrl` | 119 | 设置页、控制中心、参数面板、密码页 |
| `DeviceSystem` | 66 | 系统设置条目（语言/时间/重置/休眠…） |
| `Liveview` | 65 | 预览层、状态条、录制指示、对焦 OSD |
| `Playback` | 60 | 回放/相册 |
| `GlobalPop` | 48 | 弹窗、Toast、确认框、蓝牙配对 |
| `FactoryTest` | 45 | 工厂测试页（含 DebugInfoDisplayPage） |
| `DevicePlayback` | 44 | 回放设置 |
| `Test` / `Tests` | 44 / 25 | 测试壳（`OsmoGui::OsmoApp` 的兄弟 `Test::TestApp`） |
| `DeviceCamera` | 37 | 曝光/白平衡/分辨率等参数模型 |
| `DeviceGimbal` | 35 | 云台 |
| `Core` | 31 | EW 框架基类 |
| `DjiData` | 31 | 数据绑定 |
| `ImageSetting` | 25 | 画质面板 |
| `Menu` | 25 | 菜单基础组件 |
| `DjiWebView2` | 22 | WebView 壳 + 大量基类别名 |
| `Views` / `Widgets` / `Graphics` / `Effects` | 13 / 9 / 6 / 18 | Mosaic 框架 |
| `Archway` | 15 | 与 Mimo 通信的架构层（Camera/Gimbal/Pages/Storage/Power/Tracking…） |
| `MetaData` | 24 | 媒体元数据（最大类 0x4c030） |

### 2.2 继承根与深度

**根类（无父 vtable，653 个）**中真正有意义的：

- 视图体系：`Core::View`（`__vmt_CoreView`）→ `Core::LineView` / `Core::QuadView` / `Core::RectView`
- 非视图对象：`Core::Event`、`Core::Task`、`Core::TaskQueue`、`Core::Time`、`Core::Resource`、`Core::PropertyObserver`、`Core::DialogContext`、`Core::LayoutContext`、`Core::ModalContext`、`Core::CursorHit`、`Core::KeyPressHandler`
- `Archway::*` 15 个（与 Mimo/DUSS 的桥）
- 其余 600 多个是"父类未带魔数"的叶子节点（EW 的抽象基类/接口不生成完整 vtable）

继承深度分布（0–9）：

```
depth 0: 653   depth 1: 74    depth 2: 29    depth 3: 135   depth 4: 115
depth 5: 59    depth 6: 98    depth 7: 44    depth 8: 43    depth 9: 13
```

`Core::View` 分支（截取）：

```
Core::View
├─ Core::LineView → Views::Line
├─ Core::QuadView
│  ├─ Core::SimpleTouchHandler → DjiWebView2::SimpleTouchHandler
│  └─ Views::WarpView → Views::WarpGroup / Views::WarpImage → DjiWebView2::WarpImage
└─ Core::RectView
   ├─ Views::Text / Views::Rectangle / Views::Image        （直接继承 RectView）
   └─ Core::Group                                          ← 所有容器的基类
      ├─ CameraCtrl::CtrlCenterBasicButton / SlideBar / TextCombo / NumberList …
      ├─ Core::Root                                        ← 应用根（size 0x4b0）
      │  ├─ OsmoGui::OsmoApp                               ← 后屏应用（size 0x4ce0）
      │  └─ Test::TestApp → Tests::TestMainApp
      ├─ Core::HorizontalList / Core::VerticalList → DjiCore::DjiVerticalList / DjiWebView2::VerticalList
      ├─ DjiCore::DjiGroup
      │  ├─ OsmoGui::OsmoBasePage
      │  │  ├─ CameraCtrl::CameraCtrlPage
      │  │  ├─ LockScreen* / SnapshotSwipePage / ModePromptPage …
      │  │  └─ DjiWebView2::OsmoBasePage → FactoryTest::DebugInfoDisplayPage / GlobalPop::DPModeSwitcher / ImageSetting::ImageSettingPannel
      │  ├─ Liveview::StorageStatus / PlayBackIcon / IqDumpHint
      │  └─ FactoryTest::DebugRect
      └─ …
```

（完整 1,263 类清单见 `EWUI-CLASSES.csv`，字段：class / vtable / size / base_size / parent。）

---

## 3. vtable 布局（EW 类对象 ABI）

实测结构（`Core::Group` @ `0x387d010`）：

```
+0x000  u32   0x434C4153            ; 'SALC' 魔数（类表标识）
+0x004  u32   pad
+0x008  char* "Core::Group"         ; 类名（dump 用 *(vptr+8) 即得）
+0x010  void* 0x387CF00             ; 父类 vtable（Core::RectView）
+0x018  void* 0x22539F8             ; 类信息/成员表指针（本工具不解引用）
+0x020  u32   0x000000A8            ; 实例字节数（EwNewObjectIndirect 用它分配）
+0x024  u32   0x00000060            ; 基类（Core::RectView）字节数
+0x028  …     0xA0 / 0xA0 / 0xA0    ; 方法表分区元数据（每段起始槽偏移）
+0x040  方法槽 0  = __Init          ; 之后每 8 字节一个槽
+0x048  方法槽 1  = __ReInit
+0x050  方法槽 2  = __Done
+0x058  方法槽 3  = initLayoutContext
…
+0x140  方法槽 32 = Add             ; Core::Group 的最后一槽
```

反汇编证据：

```asm
; EwNewObjectIndirect(class, param)   RTE 0x1eef0
ldr   w8, [x0]            ; magic
mov   w9, #0x4153
movk  w9, #0x434c, lsl #16
cmp   w8, w9
b.ne  reject              ; 不是 EW 类 → 报错
ldr   w8, [x20, #0x20]    ; ← 对象大小
add   w0, w8, #8
bl    alloc               ; 8 字节头部 + 对象体
…
ldr   x10, [x20, #0x40]   ; ← 方法槽 0 = __Init
blr   x10
```

```asm
; EwCastObject(obj, class)            RTE 0x1f390
ldr   x8, [x0]            ; vptr
cmp   x8, x1
b.eq  ok
loop:
ldr   x8, [x8, #0x10]     ; ← 父类 vtable
cmp   x8, x1
b.ne  loop
```

```asm
; CoreGroup__Add 是 16 字节跳板（导出名只是 offset 包装）
ldr   x8, [x0]            ; vptr
ldr   x16, [x8, #0x140]   ; ← 槽 32 = Add
br    x16
```

**方法槽全表（Core::Group，33 槽）**：

| 槽 | 偏移 | 名字 | 槽 | 偏移 | 名字 |
|---|---|---|---|---|---|
| 0 | 0x40 | `__Init` | 17 | 0xc8 | `OnSetOpacity` |
| 1 | 0x48 | `__ReInit` | 18 | 0xd0 | `OnSetVisible` |
| 2 | 0x50 | `__Done` | 19 | 0xd8 | `DispatchEvent` |
| 3 | 0x58 | `initLayoutContext` | 20 | 0xe0 | `BroadcastEvent` |
| 4 | 0x60 | `GetRoot` | 21 | 0xe8 | `UpdateLayout` |
| 5 | 0x68 | `Draw` | 22 | 0xf0 | `UpdateViewState` |
| 6 | 0x70 | `HandleEvent` | 23 | 0xf8 | `InvalidateArea` |
| 7 | 0x78 | `CursorHitTest` | 24 | 0x100 | `FindViewAtPosition` |
| 8 | 0x80 | `ArrangeView` | 25 | 0x108 | `FindNextView` |
| 9 | 0x88 | `MoveView` | 26 | 0x110 | `FindSiblingView` |
| 10 | 0x90 | `GetExtent` | 27 | 0x118 | `RestackBack` |
| 11 | 0x98 | `ChangeViewState` | 28 | 0x120 | `RestackTop` |
| 12 | 0xa0 | `OnSetBounds` | 29 | 0x128 | `Restack` |
| 13 | 0xa8 | `recalculateLayout` | 30 | 0x130 | `Remove` |
| 14 | 0xb0 | `OnSetFocus` | 31 | 0x138 | `AddBehind` |
| 15 | 0xb8 | `OnSetBuffered` | 32 | 0x140 | `Add` |
| 16 | 0xc0 | `OnSetEnabled` | | | |

`Core::Root` 在此之上追加 3 槽（实测 `Core::Root` vtable 0x387cb68）：

| 槽 | 偏移 | 名字 |
|---|---|---|
| 33 | 0x148 | `DriveKeyboardHitting` |
| 34 | 0x150 | `DriveMultiTouchMovement` |
| 35 | 0x158 | `DriveMultiTouchHitting` |

---

## 4. 实例布局（对象内存）

### 4.1 通用头（Core::Object + Core::View）

| 偏移 | 类型 | 含义 | 证据 |
|---|---|---|---|
| `+0x00` | vtable* | 类 vtable | `EwClassOf` = `ldr [x0]` |
| `+0x08` | — | Core::Object 内部字段（RTE `XObject__Init` 初始化） | 未逐字段确认 |
| `+0x18` | vtable* | 视图接口 vptr，与 `+0x00` 同值 | `CoreView__Init` 两次 `str x8` |
| `+0x28` | ptr | 兄弟/布局链（`CoreGroup_Remove` 读） | 反汇编 |
| `+0x30` | Core::Group* | 父节点 | `CoreGroup_Add/Remove` 校验 `[child+0x30]==self` |
| `+0x38` | ptr | 兄弟链（`CoreGroup_Remove` 读） | 反汇编 |
| `+0x40` | u32 | flags（可见/启用/缓冲/焦点等位域） | `CoreView__Init` 写 0x103；Group 写 0x801f |
| `+0x44` | i32 | 同级顺序（z-order） | `CoreGroup_Add` 比较 `[x+0x44]` |
| `+0x48` | u32 | 初始化时写 0x14（View/Group/TouchHandler 都写同值，语义未确认，可能是"视图类别"） | `CoreView__Init` 等 |
| `+0x50` | AcRect | bounds `{x1,y1,x2,y2}`（4×i32） | `CoreGroup_OnSetBounds` 直接 `ldp` 读 |
| `+0x68` | ptr | 子链表头（Group） | `CoreGroup_Add` 读 `[self+0x68]` |
| `+0x78` | ptr | 绑定的位图资源（Group） | `CoreGroup_OnSetBounds` → `ResourcesBitmap__OnSetFrameSize` |
| `+0xa0` | u32 | Group 的某默认值（0xff） | `CoreGroup__Init` 写；对象大小 0xa8 |

### 4.2 关键类的对象大小与已知字段

对象大小取自 `vtable+0x20`（本工具自动导出），字段偏移来自反汇编和运行时探测：

| 类 | 对象大小 | 已知字段 |
|---|---:|---|
| `Core::View` | 0x50 | 通用头（Core::Object + View 接口） |
| `Core::RectView` | 0x60 | 只有通用头 + bounds |
| `Core::QuadView` | 0x70 | 四点模型（触摸） |
| `Core::SimpleTouchHandler` | 0x120 | `+0x40`=0x11b、`+0x48`=0x14、`+0x100`/`+0x114` 触摸参数 |
| `Views::Text` / `Views::Rectangle` / `Views::Image` | 0xd0 / 0x78 / 0xa8 | 文本/矩形/位图叶子控件 |
| `Core::Group` | 0xa8 | `+0x68` children、`+0x78` bitmap、`+0xa0` 默认值 |
| `Core::Root` | 0x4b0 | Root 专有输入/焦点状态；`TestTestApp` 把 Application 内嵌在 `+0x4b0` |
| `OsmoGui::OsmoApp` | 0x4ce0 | `+0x4cd0` 屏幕方向（0–3，触摸坐标变换用） |
| `CameraCtrl::CameraSettingPage` | 0x2868 | `+0x13f8` 列表、`+0x1568` 当前项、`+0x1770` 列表加载槽、`+0x1ab4` 索引、`+0x2860` 原生项数（32） |
| `Widgets::ListItem` | 0x2320 | `+0x2300` `P2_Option` 位域 |
| `Widgets::VerticalList` | 0x6c8 | `+0x6b8` 项数、`+0x6c0` 滚动偏移 |
| `CameraCtrl::ControlCenterPage` | 0x9540 | 8 个 `CtrlCenterBasicButton` 子项 |
| `Liveview::LiveviewLayer` | 0x1e048 | 预览层（含 40+ 子视图） |
| `Liveview::LiveviewPage` | 0x1deb0 | 预览页 |
| `CameraCtrl::CameraSettingWlMicSubPage` | 0x37020 | 无线麦设置（140 KB 对象） |
| `MetaData::MetadataClass` | 0x4c030 | 媒体元数据（311 KB，全库最大） |

**自检关系**：`Root.size(0x4b0) == OsmoApp.base(0x4b0)`、`Group.size(0xa8) == Root.base(0xa8)`、`RectView.size(0x60) == Group.base(0x60)`，说明 `+0x20/+0x24` 语义正确。

---

## 5. 对象生命周期与锁

```
应用启动
  └─ EwNewObjectIndirect(class, param)        RTE 0x1eef0
       ├─ 校验 class[0] == 'SALC'
       ├─ size = class->size (+0x20)
       ├─ 分配 8 + size，头 8 字节挂入全局对象链（RTE .bss 0x108090）
       ├─ memset 对象体
       ├─ 写入 vptr = class
       └─ 调用 class->__Init()（+0x40）
            ├─ Core::Object 部分：XObject__Init（RTE 导入）
            ├─ Core::View 部分：写 +0x18/+0x00 vptr、+0x40 flags、+0x48 = 0x14（类别值）
            └─ 子类部分：初始化自己的字段
```

`EwLockObject(obj)` 的实现揭示它不是互斥：

```asm
; EwLockObject   RTE 0x1f450
mov   w0, #0x18
bl    alloc                 ; 0x18 字节节点
str   x19, [x0, #0x10]      ; node->object = obj
ldr   x9, [x8, #0x98]       ; 全局锁定链头
stp   x9, xzr, [x0]         ; node->next = head, node->prev = 0
…
str   x0, [x8, #0x98]       ; 头插
```

用途：更新/绘制期间把对象登记为"正在使用"，避免被 `EwUnlockObject` 之外的路径回收；对应 `EwUnlockObject`（156 B）从链上摘除。**没有等待/唤醒语义**——真正串行化靠 GUI 单线程。

---

## 6. 事件与帧循环

### 6.1 GUI service 上下文

`get_gui_service_handle()`（`dji_gui` 0x455420）返回固定地址 `0x394c248`（`.bss` 内），即 EW 的 GUI service 句柄。其字段布局（实测）：

```
service + 0x70   user event 回调函数指针
service + 0x78   user event 用户参数
service + 0x80   int32_t* changed 输出指针
```

`EwGuiRegisterUserEvent(service, cb, user, changed)` 反汇编只有 6 条有效指令：

```asm
bti   c
cbz   x0, ret
cbz   x1, ret
stp   x1, x2, [x0, #0x70]   ; cb, user
str   x3, [x0, #0x80]       ; changed
ret
```

即：**它是纯注册，不分配、不加锁**。回调在 EW 主线程（`ew_gui_thread`）每帧被调用，参数 `changed` 置 1 触发重绘。这也解释了插件里 `attach_extension` 要先检查 `service+0x70..0x88` 三个槽是否为空——EW 不检查重复注册。

### 6.2 帧计数与时钟

- `EwUpdateCycle`：RTE 的全局 u32（`0x1081d4`，`EwUpdateCycle` 为 OBJECT/4 字节）。设备实测每帧递增（菜单打开期间 300→1300 只用几十秒）。
- `EwGetTicks()`：`clock_gettime(CLOCK_MONOTONIC)` → 毫秒（用魔数 `0x431bde82d7b634db` 做 ns→ms 的乘法位移）。
- 观测经验：`callback_ticks`（自定义回调次数）通常是 `ew_update_cycle`（帧数）的数十倍到百余倍（实测 60,000/481 ≈ 125×、80,000/1,300 ≈ 61×），说明 EW 在两次绘制之间仍会多次调用用户回调（空闲 tick），因此**不能用回调次数当帧数**。

---

## 7. 输入链路（触摸）

```
dev/input/event6 (fts_ts_3269)
   │  BSP 读事件（libewplatform_unity: epoll/uinput）
   ▼
Core::QuadView（四点模型）
   ├─ CoreQuadView__OnSetPoint1..4
   ▼
Core::SimpleTouchHandler（vtable 0x387d9f8，size 0x120，基类 QuadView 0x70）
   │  CoreSimpleTouchHandler__Init: +0x40=0x11b, +0x48=0x14, +0x100=0x...
   ▼
Core::Root
   ├─ +0x148 DriveKeyboardHitting(root, ...)
   ├─ +0x150 DriveMultiTouchMovement(root, id, point)
   └─ +0x158 DriveMultiTouchHitting(root, down, id, point)
         └─ 命中测试：CursorHitTest → FindViewAtPosition → 逐级
               └─ 目标控件：HandleEvent / ListItem 的 press slot
```

**坐标**：触摸面是 **400×712**（物理），根画布 `OsmoGui::OsmoApp` 是 **712×712**，可见区 712×400。`OsmoApp +0x4cd0` 存屏幕方向（0–3），EW 侧按方向做 90° 旋转/镜像：

| 方向 | 变换（scene → physical） |
|---|---|
| 0 | `(x, y)` |
| 1 | `(y, 712-x)` |
| 2 | `(400-x, 712-y)` |
| 3 | `(400-y, x)` |

实测：向 root 注入 `DriveMultiTouchHitting(root, 1, 0, p)` + `(root, 0, 0, p)` 等价一次点击，能穿过原生控件（列表项、按钮）并触发其 slot；合成 swipe 需要中间插入 `DriveMultiTouchMovement` 序列。

**触摸的双重所有者问题**：DJI 的 EW GUI 与 weston 的 Wayland 客户端（Chrome/自定义桌面）会争抢同一触摸设备。插件的做法是只在 EW 内合成事件（不碰 `/dev/input`），而独立桌面（action-desktop）用 `EVIOCGRAB` 独占，二者互斥。

---

## 8. 渲染与显示

- **后端**：`libewrte_gfx_soft_ttfe.11.00.so` = EW 软件光栅 + FreeType。导出 814 个函数，其中 `FT*` 146 个、`EwCopy*/EwWarp*` 光栅原语 60+、`EwBmp*` 位图解码、`EwBidi*` 双向文本、`EwAddHeapMemoryPool` / `EwAllocTask` 内存与任务。
- **提交边界**：`EwBspDisplayCommitBuffer` / `EwBspDisplayWaitForCompletion`（RTE 导出，BSP 侧实现），对应 KMS 的 buffer commit + 完成等待。
- **输出格式**：AR24（BGRA8888），后屏物理缓冲 **448×712，pitch 1792 B**，可见 400×712；`gui_display.py` 抓帧后旋转 90° 得到 712×400 的 PNG。
- **双缓冲与帧证据**：可通过只读 DRM（`GETFB2` + `PRIME_HANDLE_TO_FD`）读当前 scanout plane；GUI 图层与视频预览是不同 plane（实测 plane 158 = GUI，plane 139 = 小平面）。判断"画面真的更新了"需要同时看 EW 绘制计数、像素哈希、KMS retire 时间与 underrun 计数——只看进程存活会漏掉"绘制在跑但显示停更"的故障（作者记录过一次）。
- **性能画像**：全 CPU；`OsmoApp` 对象 0x4ce0、`LiveviewLayer` 0x1e048，配合 4 MB 级堆池（RTE `EwAddHeapMemoryPool`），说明内存预算按"页面常驻"设计，而不是频繁重建。

---

## 9. 资源与字体

| 符号 | 作用 |
|---|---|
| `ResourcesFont__Init/__Done/freeFont` | 字体资源生命周期 |
| `ResourcesFont_GetTextAdvance` / `GetTextColumnAtPosition` | 排版/命中 |
| `EwLoadResource(res, class)` | 资源实例化（字体、位图） |
| `FontsSize32Default` / `FontsSize32ZH` | 32px 默认/中文字体资源符号（`dji_gui` 导出） |
| `ResourcesBitmap__OnSetFrameSize` | 位图帧尺寸（`CoreGroup_OnSetBounds` 在 `+0x78` 位图上调用） |

中文字体走 `FontsSize32ZH`；插件里判断"字符串含 ≥0x80 字节就用 ZH 字体"是有效做法（`ui.c` 实测）。EW 没有位图加载器给面板用，所以二维码是用 `ViewsRectangle` 逐行合并画的。

---

## 10. 插件与扩展点

### 10.1 显示插件配置

`/etc/disp0_plugins_config.json` 四个 creator（后屏）：

| creator | 默认库 | 作用 |
|---|---|---|
| `gui_lpc_proxy_create` | `libgui_lpc_proxy.so` | 低功耗控制代理（host_id_offset / publisher_status / register_callback） |
| `gui_image_loader_create` | `libgui_image_loader.so` | 图像加载（`image_loader_*`，可被替换） |
| `wireless_mic_proxy_create` | `libgui_wireless_mic.so` | 无线麦按键注入（key_code/path） |
| `gui_virtual_key_proxy_create` | `libgui_virtual_key_proxy.so` | 虚拟按键（QS_key_code） |

插件 ABI：`int creator(const char *parameters, void **out_interface)`，参数串是 `key=value;` 拼接；返回 0 且 `*out_interface != NULL` 表示成功。**替换 image_loader 是官方允许的扩展点**（action-control 的做法）。

### 10.2 通过 LD_PRELOAD 改 weston（另一条路）

action-desktop 的 `libwfix` 用 `LD_PRELOAD` 改 weston 的 `xdg_toplevel` 方法表（删 `set_position`、把 seat 参数标可空），让标准 Wayland 客户端（Chrome、LVGL 桌面）能连上 DJI 定制合成器。它与 EW 无关，但同属"不改固件、运行时改写 ABI"的思路。

---

## 11. 逆向方法学（可复现）

### 11.1 三个必踩的坑

1. **vaddr ≠ 文件偏移**：`dji_gui` 的 `.data.rel.ro` 有 0x10000 的对齐间隙（addr `0x3846ea8` vs file off `0x3836ea8`）。直接按 vaddr 读文件会整体错位，表现为"vtable 里全是垃圾/字符串错位"。必须按 program header 或 section 映射。
2. **`__vmt_*` 不是 Itanium vtable**：没有 offset-to-top/typeinfo，而是 EW 自定义头（magic/name/parent/size）。用 `*(vptr+8)` 读类名是对的；用 Itanium 规则解析会得到 `0x197` 这种伪值。
3. **同名符号有 UND 与 DEF 两份**：`EwCastObject` 在 `dji_gui` 里是导入（`st_value=0`），真正的实现在 RTE。查找时要过滤 `st_value != 0`。

### 11.2 工具

`ewtool.py`（随本文交付）：

```bash
python ewtool.py classes dji_gui_on_disp0 -o ew_classes.csv   # 1263 类：名字/vtable/大小/基类/父类
python ewtool.py class   dji_gui_on_disp0 --name "Core::Root" # 打印 vtable 方法槽
python ewtool.py tree    dji_gui_on_disp0 --root "Core::View" --depth 6
```

配套脚本思路（本文使用的临时脚本已固化）：

- 类表：扫描 `.data.rel.ro` 的 `SALC` 魔数 → `+0x08` 名字、`+0x10` 父类、`+0x20/+0x24` 大小；
- 反汇编：capstone AArch64，按 dynsym 的 `st_value` 定位，`bl/b` 目标回查符号名；
- 运行时：向 GUI 注入探针（注册 user event、遍历 root 子视图、dump 类名/bounds），或用只读 DRM 抓帧。

### 11.3 运行时探针最小骨架

```c
/* 编译: zig cc -target aarch64-linux-gnu.2.35 -shared -fPIC -O2 */
typedef struct { void *object; void (*method)(void *, void *); } AcSlot;

static void *(*cast)(void *, void *);
static void *(*next_view)(void *, void *, unsigned);
static void (*lock)(void *), (*unlock)(void *);
static void *group_class, *root_class;

static void tick(void *ctx, int *changed)
{
    void *root = *(void **)ctx;              /* service+0x00 持有 Application/Root */
    if (!root) return;
    void *child = NULL;
    while ((child = next_view(root, child, 0))) {
        if (cast(child, group_class)) {
            const char *name = *(const char **)(*(void **)child + 8);  /* vtable+8 */
            /* name 即 "CameraCtrl::CameraSettingPage" 之类 */
        }
    }
    if (changed) *changed = 0;               /* 只读，不触发重绘 */
}

int init(void *service)
{
    unsigned int *cycle = dlsym(RTLD_DEFAULT, "EwUpdateCycle");  /* 只读诊断 */
    cast = dlsym(RTLD_DEFAULT, "EwCastObject");
    next_view = dlsym(RTLD_DEFAULT, "CoreGroup_FindNextView");
    lock = dlsym(RTLD_DEFAULT, "EwLockObject");
    unlock = dlsym(RTLD_DEFAULT, "EwUnlockObject");
    group_class = dlsym(RTLD_DEFAULT, "__vmt_CoreGroup");
    void (*reg)(void *, void *, void *, int *) = dlsym(RTLD_DEFAULT, "EwGuiRegisterUserEvent");
    reg(service, tick, service, NULL);
    return 0;
}
```

（真实插件要遵守：只在 GUI 线程碰对象；IO/HTTP 放 worker 线程；注册前检查 `service+0x70/+0x78/+0x80` 是否为空。）

---

## 12. 可操作配方（全部在本机实测过）

| 目标 | 做法 | 风险 |
|---|---|---|
| 在原生设置列表末尾加一项 | 劫持 `CameraSettingPage+0x1770` 的列表加载 slot，在 `index==count` 时改写 ListItem | 中：偏移错会写坏对象 |
| 打开一个覆盖面板 | 新建 `Core::Group`，`lock` 后挂到 settings/liveview 上，加背景、`CoreSimpleTouchHandler` 拦截触摸 | 中：需正确的 bounds/父子关系 |
| 合成一次点击 | `DriveMultiTouchHitting(root,1,0,p)` + `(root,0,0,p)`，p 按方向字段逆变换 | 低：等同真实触摸，可能误触 |
| 只读抓帧 | DRM `GETFB2` + `PRIME_HANDLE_TO_FD`，读 plane 像素转 PNG | 低：只读 |
| 读对象树 | `FindNextView` 递归 + `vtable+8` 名字 + `+0x50` bounds | 低：只读（需在 GUI 线程） |
| 挂菜单/面板后验证 | 读 `status.json` 式的计数（callback_ticks/update_cycle/menu_loads/native_items） | 低 |

实测截图（本机 AC204，`b790…` 固件，装了本地适配的 action-control 插件）：

![原生设置列表末尾的 Action Control 项](../../.repos/ac-local/evidence4/00-native-gui.png)

![点开后的原生面板（二维码/开关/返回）](../../.repos/ac-local/evidence6/00-native-gui.png)

---

## 13. 边界与风险

1. **指纹绑定**：类名/偏移/对象大小都随固件变化。`30eb933b…`（作者机）与 `b790d976…`（本机）虽然 EW 版本同为 11.00、类树一致（32 项原生设置、偏移全中），但**指纹不同**，插件必须显式放行；换机型（Action 4/5/6、前屏 disp1）不保证。
2. **前后屏两套**：`dji_gui_on_disp1` 是独立二进制（54 MB），类集合与偏移都不同；任何"后屏经验"不能直接套前屏。
3. **显示冻结史**：作者记录过一次"EW 回调继续、显示停更"的冻结，恢复靠整机重启。写路径（挂面板、改列表计数）必须以只读探针 + 逐项验证为前提。
4. **线程约束**：EW 对象只能在 `ew_gui_thread` 操作；跨线程必须用原子状态 + 在 tick 里消费（action-control 的 `hotspot_request` 就是模板）。
5. **内存**：页面对象 0x1e048/0x37020 级别，堆池按常驻设计；插件里避免大分配与长期持有对象引用。
6. **未验证项**：`+0x08` 字段语义、`vtable+0x18` 类信息表结构、`+0x28` 方法表分区元数据的确切含义、`XObject__*` 全部字段。这些不影响已给出的用法，但做深度改造前应补测。

---

## 附录 A：Core::Root 方法槽（36）

`__Init, __ReInit, __Done, initLayoutContext, GetRoot, Draw, HandleEvent, CursorHitTest, ArrangeView, MoveView, GetExtent, ChangeViewState, OnSetBounds, recalculateLayout, OnSetFocus, OnSetBuffered, OnSetEnabled, OnSetOpacity, OnSetVisible, DispatchEvent, BroadcastEvent, UpdateLayout, UpdateViewState, InvalidateArea, FindViewAtPosition, FindNextView, FindSiblingView, RestackBack, RestackTop, Restack, Remove, AddBehind, Add, DriveKeyboardHitting, DriveMultiTouchMovement, DriveMultiTouchHitting`

## 附录 B：EW 运行时导出分组（RTE 11.00，592 个 `Ew*`）

| 组 | 代表符号 |
|---|---|
| 对象/类 | `EwCastObject`、`EwCastClass`、`EwClassOf`、`EwNewObjectIndirect`、`EwLockObject`、`EwUnlockObject` |
| 字符串 | `EwNewStringUtf8`、`EwConcatString`、`EwStringParseUInt32`、`EwCompString`、`EwCreateBidi` |
| 位图 | `EwCreateBitmap`、`EwLoadBitmap`、`EwBmpLoadFrame`、`EwBmpGetMetrics`、`EwFreeBitmap` |
| 图形 | `EwBeginUpdate`、`EwBeginUpdateArea`、`EwCopyBitmap`、`EwCopyIndex8Row*`、`EwWarp*`、`EwAddSubPath*`、`EwCloseSubPath` |
| 文本/Bidi | `EwBidiProcess`、`EwBidiReorderChars`、`EwBidiMirrorGlyphs`、`EwIsAttrTextRTL` |
| 视口/显示 | `EwConfigViewport`、`EwDoneViewport`、`EwBspDisplayCommitBuffer`、`EwBspDisplayWaitForCompletion` |
| 任务/时间 | `EwAllocTask`、`EwAllocTasks`、`EwCompleteTasks`、`EwGetTicks`、`EwUpdateCycle` |
| 观察者 | `EwAttachObserver`、`EwAttachObjObserver`、`EwAttachRefObserver`、`EwNotifyObjObservers` |
| 内存 | `EwAddHeapMemoryPool`、`EwAllocHeapBlock`、`EwAlloc`、`EwCopy` |

## 附录 C：交付物

| 文件 | 内容 |
|---|---|
| `EWUI-CLASSES.csv` | 1,263 个类：class / vtable / size / base_size / parent |
| `ewtool.py` | 类表扫描、方法槽打印、类树输出（纯标准库，无第三方依赖；反汇编脚本另用 capstone） |
| 本文 | 结构、ABI、布局、链路、方法学、配方 |

## 附录 D：设备侧取证命令（复跑用）

```bash
# 固件指纹
sha256sum /usr/bin/dji_gui_on_disp0 /usr/bin/dji_gui_on_disp1 \
          /usr/lib/libewplatform_unity.so /usr/lib/libewrte_gfx_soft_ttfe.11.00.so \
          /usr/lib/libewrte_gfx_soft.9.30.so

# 类目录 / 导入导出
readelf -sW /usr/bin/dji_gui_on_disp0 | grep -c __vmt_
readelf -d  /usr/bin/dji_gui_on_disp0 | grep NEEDED

# 运行时对象树（需已注入探针）
cat /run/action-control-ui-persist/tree.txt
cat /run/action-control-ui-persist/status.json

# 只读抓帧
python3 tools/gui_display.py --serial <SN> --capture
```

---

*本文所有偏移与大小均来自 `b790d976…` 固件的静态解析与运行时探测；标注"推断/未验证"的条目不要当作契约。*
