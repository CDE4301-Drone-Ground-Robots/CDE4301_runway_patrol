import os

Import("env")

project_dir = env.subst("$PROJECT_DIR")
framework_dir = env.PioPlatform().get_package_dir("framework-stm32cubef4")
freertos_dir = os.path.join(framework_dir, "Middlewares", "Third_Party", "FreeRTOS", "Source")

fpu_flags = [
    "-mfpu=fpv4-sp-d16",
    "-mfloat-abi=hard",
]

# Apply Cortex-M4F hard-float flags globally (HAL, CMSIS, FreeRTOS, and app)
# to match prebuilt ROS 2 Jazzy libmicroros.a (fpv4-sp-d16-hard).
# Put -I microros_app/Inc directly in CCFLAGS so it always precedes PlatformIO's
# default -I Core/Inc (ensuring microros_app/Inc/stm32f4xx_hal_conf.h with
# HAL_TIM_MODULE_ENABLED is picked up by both FrameworkHALDriver and app code).
microros_inc = os.path.join(project_dir, "microros_app", "Inc")

env.Prepend(
    CCFLAGS=[f"-I{microros_inc}"]
)
env.Append(
    ASFLAGS=fpu_flags,
    CCFLAGS=fpu_flags,
    LINKFLAGS=fpu_flags,
)

# Prepend microros_app/Inc before Core/Inc and framework HAL headers so
# microros_app/Inc/stm32f4xx_hal_conf.h (TIM6 enabled, FreeRTOS-safe tick prio)
# and microros_app/Inc/FreeRTOSConfig.h take precedence.
env.Prepend(
    CPPPATH=[
        os.path.join(project_dir, "microros_app", "Inc"),
        os.path.join(project_dir, "micro_ros_prebuilt", "include"),
        os.path.join(project_dir, "Middlewares", "ST", "STM32_USB_Host_Library", "Core", "Inc"),
        os.path.join(project_dir, "Middlewares", "ST", "STM32_USB_Host_Library", "Class", "HID", "Inc"),
        os.path.join(freertos_dir, "include"),
        os.path.join(freertos_dir, "CMSIS_RTOS_V2"),
        os.path.join(freertos_dir, "portable", "GCC", "ARM_CM4F"),
    ]
)

# Compile project's custom-patched USB Host library (GameSir XInput + HID support)
usbh_root = os.path.join(project_dir, "Middlewares", "ST", "STM32_USB_Host_Library")
env.BuildSources(
    os.path.join("$BUILD_DIR", "USBHostCore"),
    os.path.join(usbh_root, "Core", "Src"),
    src_filter=["+<*.c>"],
)
env.BuildSources(
    os.path.join("$BUILD_DIR", "USBHostHID"),
    os.path.join(usbh_root, "Class", "HID", "Src"),
    src_filter=["+<*.c>"],
)

# Compile FreeRTOS v10.3.1 + CMSIS_RTOS_V2 + ARM_CM4F port + heap_4 as direct objects
# so SVC_Handler, PendSV_Handler, and SysTick_Handler reliably override startup weak symbols
env.BuildSources(
    os.path.join("$BUILD_DIR", "FreeRTOS"),
    freertos_dir,
    src_filter=[
        "-<*>",
        "+<croutine.c>",
        "+<event_groups.c>",
        "+<list.c>",
        "+<queue.c>",
        "+<stream_buffer.c>",
        "+<tasks.c>",
        "+<timers.c>",
        "+<CMSIS_RTOS_V2/cmsis_os2.c>",
        "+<portable/GCC/ARM_CM4F/port.c>",
        "+<portable/MemMang/heap_4.c>",
    ],
)
