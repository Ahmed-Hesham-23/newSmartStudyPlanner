cmake_minimum_required(VERSION 3.20)
project(newSmartStudyPlanner)

set(CMAKE_CXX_STANDARD 20)

# ── Force static linking so the .exe runs without missing DLL errors ───────
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -static-libgcc -static-libstdc++ -static")

# ── httplib needs Winsock2 on Windows ──────────────────────────────────────
if(WIN32)
    set(HTTPLIB_LIBS ws2_32 wsock32)
    enable_language(RC)
    set(APP_ICON_RC app_icon.rc)
else()
    set(HTTPLIB_LIBS "")
    set(APP_ICON_RC "")
endif()

add_executable(newSmartStudyPlanner
        main.cpp
        Classes.h
        Classes.cpp
        Chatbot.h
        Chatbot.cpp
        Users.cpp
        Users.h
        HttpServer.h
        HttpServer.cpp
        httplib.h
        ${APP_ICON_RC}
)

target_link_libraries(newSmartStudyPlanner PRIVATE ${HTTPLIB_LIBS})