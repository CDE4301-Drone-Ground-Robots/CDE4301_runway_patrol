import os

Import("env")

project_dir = env.subst("$PROJECT_DIR")

# Link prebuilt ROS 2 Jazzy libmicroros.a BEFORE libc/libgcc/libm
env.Append(
    LIBPATH=[os.path.join(project_dir, "micro_ros_prebuilt", "lib")]
)
env.Prepend(
    LIBS=["microros"]
)
