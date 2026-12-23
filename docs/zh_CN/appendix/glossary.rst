术语表
======

:link_to_translation:`en:[English]`

产品与固件
----------

Host
    由 Core、内置适配器和配套服务组成的 MiniHub 固件。运行该固件的中枢设备称为 Hub。

Core
    各产品共用的核心组件，统一管理点位、命令和事件，不区分设备协议和类型。

产品
    ``application/`` 下可独立构建的工程，目录名即产品名，例如 ``minihub``。
    产品定义板级配置、分区表、构建选项和出厂配置，见 :doc:`/products_and_field/host_products/index`。

SKU（Stock Keeping Unit，库存单位）
    可单独交付的产品规格。不同规格可分别使用自己的产品目录，共用同一份 Core。

固件与镜像
    **固件** 是设备运行的软件。**镜像** 是用于烧录或校验的二进制产物，
    例如 OTA 槽中的应用程序镜像、LittleFS 镜像或合并烧录镜像。

``HUB``
    ``http://HUB/`` 中的地址占位符，不是主机名。用 :doc:`/quick_start/getting_started` 中获取的
    IPv4 地址替换。命令中的 ``$HUB`` 是 Shell 变量，按示例设置为包含 ``http://`` 的基础 URL。

设备模型与自动化
----------------

适配器（adapter）
    接入协议或服务、注册点位并处理设备命令的组件，可由 Host 或插件提供。
    配置见 :ref:`adapters-JSON`。

.. _point:

点位（point）
    Core 用一个点位表示一个逻辑设备，包含 ID、类型名、摘要值、参数、所属适配器和在线标志等。
    一个物理设备可以包含多个逻辑设备。见 :doc:`/how_the_hub_works/points_and_adapter_configuration`。

``point_id``
    点位的唯一标识符。通常采用 ``前缀.设备名`` 的形式，例如 ``sim.js_kitchen``。
    Core 要求 ID 非空，不强制两段式格式。前缀由注册方指定，不一定等于适配器名。
    规则、场景和控制命令须使用实际注册的 ID。

类型（type）
    用于查找设备类型目录的字符串，如 ``light`` 或 ``switch``，不表示通信协议。

参数（parameter）
    逻辑设备的一项属性。例如 ``props.params.brightness.value`` 表示亮度值。
    实例可指定访问权限、可见性、范围、步长和单位。字段表见 :doc:`/how_the_hub_works/points_and_adapter_configuration`。

设备类型目录
    设备类型与参数默认显示方式的对应关系。Host 加载 ``/data/config/`` 下的
    ``devices.csv`` 和 ``parameters.csv``，按参数名合并成内存中的目录。见 :doc:`/how_the_hub_works/device_types_and_widgets`。

控件（widget）
    用于显示或修改参数值的界面元素。``parameters.csv`` 的 ``ui_element`` 列指定控件 ID。

关联（associate）
    把已注册的点位绑定到指定的插件适配器，以便由该插件处理设备专用功能。

规则（rule）
    触发条件（``when``）命中且可选的附加条件（``if``）成立时，执行指定动作（``then``）。
    见 :doc:`/local_automation/rules_engine`。

场景（scene）
    可作为整体调用的一组命令，见 :doc:`/local_automation/scenes`。

事件总线
    固件内部的发布订阅机制。Web 服务将点位更新等事件转发到 ``/ws/events``，
    WebSocket 客户端可接收 ``point.updated`` 等事件。

插件与部署
----------

商店（Store）
    指设备端的 ``minihub_store`` 子系统，也指向其提供插件的服务器。设备端子系统
    负责刷新目录以及安装、升级和卸载插件。见 :doc:`/plugins_and_api/store_plugins/pack_and_deploy`。

插件打包层级
    L1 是面向已有适配器的 JSON 配置包，L2 是 JavaScript 模块。两者都可打包为
    ``.mhub`` 在商店发布。打包层级不表示 Host 的架构层次。见 :doc:`/plugins_and_api/store_plugins/plugin_overview`。

QuickJS
    运行 JavaScript 模块的嵌入式引擎。所有模块共用一个 QuickJS 工作任务，
    阻塞回调会延迟其他模块执行。见 :doc:`/plugins_and_api/store_plugins/js_javascript_plugins`。

.. only:: not hide_l3

   L3
       包含 ``.so`` 文件的原生模块，不作为商店包发布。

   MHMD
       原生模块镜像头的标识，魔数为 ``0x4D484D44``。

   ABI
       应用程序二进制接口（Application Binary Interface），规定原生模块与 Host
       之间的调用约定和可用符号。模块的 ``abi_version`` 必须与 Host 匹配，见 :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`。

   ``core_api_min`` / ``core_api_max``
       原生模块兼容的 Core API 版本范围。加载时检查 ``MINIHUB_CORE_API_VERSION``，
       不是产品固件版本。``core_api_max`` 为 0 表示不设上限。

部署根目录（deploy root）
    开发机上供 MiniHub 下载发布产物的目录树，默认 ``~/workspace/minihub_store``，
    包含 ``Stores/``、``Firmwares/``、``Assets/``、``Webs/`` 和 ``LCD_UI/``，
    由 ``tools/store_server.py`` 提供服务，主要供调试时使用。

插件目录条目（per-plugin catalog）
    本地部署目录中与 ``.mhub`` 文件并列的 ``catalog.json``，描述一个插件。
    部署服务器收到 ``GET /api/catalog`` 请求时汇总各条目，见 :ref:`rest-deploy-index`。

运行时与存储
------------

``storage`` 分区
    挂载到 ``/data`` 的 LittleFS 分区，存放配置、规则、场景、类型目录源表、
    JSON 配置包和 Web 控制台文件。

``modstore`` 分区
    挂载到 ``/store`` 的 LittleFS 分区。已安装的 JavaScript 模块位于 ``/store/modules/``。

NVS
    非易失性存储（Non-Volatile Storage）。MiniHub 使用 ESP-IDF 的 NVS 键值存储保存
    Wi-Fi 凭据、登录密码哈希等，见 :doc:`/how_the_hub_works/on_device_persistent_storage`。

热重载
    无需重启设备即可重新加载配置、适配器和模块。完整重载与单个适配器的软重载范围不同，
    见 :doc:`/how_the_hub_works/host_architecture_and_runtime`。

控制台（Web 控制台）
    MiniHub 提供的浏览器界面。见 :doc:`/quick_start/web_console`。

MCP
    模型上下文协议（Model Context Protocol）。:doc:`设备端 MCP 服务 </plugins_and_api/api_reference/mcp_api>` 通过 HTTP
    提供操作运行中 Hub 的工具；:doc:`开发机上的插件 MCP 服务 </plugins_and_api/developing_minihub_with_ai_assistants>` 通过标准输入输出
    提供创建、校验和打包插件的工具。
