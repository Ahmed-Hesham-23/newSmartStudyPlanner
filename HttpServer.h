#pragma once
// ============================================================================
// HttpServer.h  —  Thin REST bridge between the web GUI and the C++ backend
// Runs a cpp-httplib server on localhost:8765 in a background thread.
// ============================================================================

#include <string>
#include <functional>

class Student;
class PlannerEngine;
class StudyChatbot;
class AuthManager;
struct ActiveSession;

class HttpServer {
public:
    HttpServer(Student*&        studentRef,
               PlannerEngine*& engineRef,
               StudyChatbot&   chatbot,
               AuthManager&    auth,
               ActiveSession&  session);

    ~HttpServer();

    // Starts the server on a background thread.
    // Returns false if the port is already in use.
    bool start(int port = 8765);

    // Stops the server and joins the thread.
    void stop();

    bool isRunning() const { return running; }

private:
    Student*&       student;
    PlannerEngine*& engine;
    StudyChatbot&   chatbot;
    AuthManager&    auth;
    ActiveSession&  session;

    bool   running = false;
    void*  serverPtr = nullptr;   // httplib::Server* stored as void* to keep httplib out of the header
    void*  threadHandle = nullptr;

    void registerRoutes();

    // JSON helpers — tiny hand-rolled implementations, no external deps
    static std::string jsonStr(const std::string& s);
    static std::string cors(const std::string& json);
};