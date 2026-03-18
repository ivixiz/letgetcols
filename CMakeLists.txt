cmake_minimum_required(VERSION 3.16)
project(letgetcols)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_AUTOMOC ON)   # ← автоматическая генерация moc
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets)

add_executable(letgetcols main.cpp)

target_link_libraries(letgetcols Qt6::Widgets)