set(headset "$ENV{BK7258_SDK_DIR}/projects/bluetooth/headset/ap")

armino_component_register(
    SRCS app_main.c headphone_audio.c cs43198.c a2dp_sink_demo.c status_screen.c board_monitor.c
         "${headset}/bt_manager.c"
         "${headset}/a2dp_sink/ring_buffer_node.c"
         "${headset}/storage/bluetooth_storage.c"
    INCLUDE_DIRS . "${headset}" "${headset}/a2dp_sink" "${headset}/storage"
    PRIV_REQUIRES bk_init bk_cli driver
)
