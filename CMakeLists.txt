cmake_minimum_required(VERSION 3.16)
project(tobii_hellogaze LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Let users pass -DTobii_ROOT or place files under thirdparty/tobii
list(APPEND CMAKE_PREFIX_PATH "${CMAKE_SOURCE_DIR}/thirdparty/tobii")

list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")
find_package(Tobii REQUIRED)

add_definitions(-DUNICODE -D_UNICODE)
add_executable(tobii_hellogaze src/main.cpp)
target_link_libraries(tobii_hellogaze PRIVATE Tobii::Tobii)

# Windows input APIs
if(WIN32)
  target_link_libraries(tobii_hellogaze PRIVATE user32 gdi32)
endif()

# Copy runtime DLL next to the exe
if(WIN32 AND TARGET Tobii::Tobii)
  add_custom_command(TARGET tobii_hellogaze POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "$<TARGET_FILE:Tobii::Tobii>"
      "$<TARGET_FILE_DIR:tobii_hellogaze>")
endif()
