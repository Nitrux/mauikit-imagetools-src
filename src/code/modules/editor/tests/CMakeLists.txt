find_package(Qt${QT_MAJOR_VERSION} ${REQUIRED_QT_VERSION} REQUIRED COMPONENTS Test)
add_executable(imagedocumenttest
    imagedocumenttest.cpp
    ../src/imagedocument.cpp
    ../src/imagedocument.h
    ../src/commands/command.cpp
    ../src/commands/transformcommand.cpp
    ../src/commands/mirrorcommand.cpp
    ../src/commands/resizecommand.cpp
    ../src/commands/cropcommand.cpp
    ../src/commands/rotatecommand.cpp)
target_link_libraries(imagedocumenttest PRIVATE OpenCVLib Qt6::Quick Qt6::Concurrent Qt6::Test)
add_test(NAME imagedocumenttest COMMAND imagedocumenttest)
