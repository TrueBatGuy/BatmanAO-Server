# Подпроект
add_executable(BatmanAO-Server "BatmanAO-Server.c")

# Проект на C, а не C++
set_property(TARGET BatmanAO-Server PROPERTY C_STANDARD 11)

# vcpkg подложит include/lib автоматически. Ищем библиотеку классическим способом:
find_path(MHD_INCLUDE_DIR microhttpd.h)
find_library(MHD_LIBRARY microhttpd)

if (NOT MHD_INCLUDE_DIR OR NOT MHD_LIBRARY)
  message(FATAL_ERROR "libmicrohttpd not found. Install via vcpkg: vcpkg install libmicrohttpd:x64-windows")
endif()

target_include_directories(BatmanAO-Server PRIVATE ${MHD_INCLUDE_DIR})
target_link_libraries(BatmanAO-Server PRIVATE ${MHD_LIBRARY})

# Для Windows нужно ещё сокеты
if (WIN32)
  target_link_libraries(BatmanAO-Server PRIVATE ws2_32)
endif()
