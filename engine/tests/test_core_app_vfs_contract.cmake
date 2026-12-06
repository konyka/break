# core_app changes level roots only through the VFS mount API: it keeps the
# VFSMountId of its root mount and calls vfs_unmount, never writing the VFS
# mount table (->mount_count / ->mounts[...]) directly.
# -DENGINE_SOURCE_DIR=<engine>
if(NOT DEFINED ENGINE_SOURCE_DIR)
    message(FATAL_ERROR "ENGINE_SOURCE_DIR is required")
endif()
file(READ "${ENGINE_SOURCE_DIR}/apps/core_app/core_app.c" app_source)
if(app_source MATCHES "->[ \t]*mount_count")
    message(FATAL_ERROR "core_app.c touches the VFS mount_count field directly; use vfs_unmount")
endif()
if(app_source MATCHES "->[ \t]*mounts[ \t]*\\[")
    message(FATAL_ERROR "core_app.c reads the VFS mount table directly; keep a VFSMountId")
endif()
if(NOT app_source MATCHES "VFSMountId" OR NOT app_source MATCHES "vfs_unmount\\(")
    message(FATAL_ERROR "core_app.c must keep a VFSMountId and replace roots with vfs_unmount")
endif()
message(STATUS "core_app VFS mount contract passed")
