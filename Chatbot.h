#pragma once
// ============================================================================
// Chatbot.h  —  AI Study Chatbot (Windows subprocess bridge to Python)
// Uses CreatePipe + CreateProcess (no POSIX headers required)
// ============================================================================

#include <string>

class Student;  // forward declaration

enum class ChatbotLaunchResult {
    Success,
    PythonNotFound,
    ScriptNotFound,
    ApiKeyMissing,
    PackageMissing,
    ProcessError,
};

class StudyChatbot {
public:
    StudyChatbot();
    ~StudyChatbot();

    StudyChatbot(const StudyChatbot&) = delete;
    StudyChatbot& operator=(const StudyChatbot&) = delete;

    ChatbotLaunchResult launch(const Student* student,
                               const std::string& scriptPath = "study_chatbot.py");

    std::string chat(const std::string& userMessage);

    bool isRunning() const;
    void shutdown();
    void runInteractiveLoop();

    static std::string describeLaunchResult(ChatbotLaunchResult r);

private:
    // Windows HANDLEs stored as void* to avoid pulling <windows.h> into header
    void* hChildStdinWrite  = nullptr;
    void* hChildStdoutRead  = nullptr;
    void* hProcess          = nullptr;
    bool  running           = false;

    static std::string buildContextJson(const Student* student);
    bool writeLine(const std::string& line);
    std::string readUntilSentinel(const std::string& sentinel = "<<<END>>>");
};