// ============================================================================
// Chatbot.cpp  —  Windows subprocess bridge to the Python/Anthropic chatbot
// ============================================================================

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "Chatbot.h"
#include "Classes.h"

#include <iostream>
#include <sstream>
#include <cstring>
#include <cstdlib>
#include <ctime>
#include <vector>

using namespace std;

// ── helpers ───────────────────────────────────────────────────────────────────
static HANDLE toHandle(void* p)    { return reinterpret_cast<HANDLE>(p); }
static void*  fromHandle(HANDLE h) { return reinterpret_cast<void*>(h); }

static string jsonEscape(const string& s) {
    string out;
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) { char b[8]; snprintf(b,sizeof(b),"\\u%04x",c); out+=b; }
                else out += c;
        }
    }
    return out;
}

// ── Run a process, capture its stdout, return exit code ───────────────────────
// Returns -1 if the process could not be created at all.
static int runAndCapture(const string& cmdLine, string& output) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength        = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hRead, hWrite;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return -1;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si{};
    si.cb         = sizeof(si);
    si.hStdOutput = hWrite;
    si.hStdError  = hWrite;
    si.dwFlags    = STARTF_USESTDHANDLES;

    PROCESS_INFORMATION pi{};
    vector<char> buf(cmdLine.begin(), cmdLine.end());
    buf.push_back('\0');

    BOOL ok = CreateProcessA(nullptr, buf.data(), nullptr, nullptr,
                             TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(hWrite);

    if (!ok) { CloseHandle(hRead); return -1; }

    // Read all output
    char ch; DWORD n;
    while (ReadFile(hRead, &ch, 1, &n, nullptr) && n > 0)
        if (ch != '\r') output += ch;
    CloseHandle(hRead);

    WaitForSingleObject(pi.hProcess, 10000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return static_cast<int>(code);
}

// ── Find Python exe that has google-genai installed ──────────────────────────
static string findPython() {
    string userProfile;
    char* up = getenv("USERPROFILE");
    if (up) userProfile = string(up);
    else    userProfile = "C:\\Users\\Ahmed Hesham";

    vector<string> candidates = {
        // Absolute path to venv in the CLion project — checked first
        "C:\\Users\\Ahmed Hesham\\CLionProjects\\newSmartStudyPlanner\\.venv\\Scripts\\python.exe",
        // Ahmed's exact pip-reported install location
        userProfile + "\\AppData\\Local\\Python\\pythoncore-3.14-64\\python.exe",
        // Standard Programs\Python locations
        userProfile + "\\AppData\\Local\\Programs\\Python\\Python314\\python.exe",
        userProfile + "\\AppData\\Local\\Programs\\Python\\Python313\\python.exe",
        userProfile + "\\AppData\\Local\\Programs\\Python\\Python312\\python.exe",
        userProfile + "\\AppData\\Local\\Programs\\Python\\Python311\\python.exe",
        userProfile + "\\AppData\\Local\\Programs\\Python\\Python310\\python.exe",
        userProfile + "\\AppData\\Local\\Programs\\Python\\Python39\\python.exe",
        // Relative venv fallback
        ".\\.venv\\Scripts\\python.exe",
        // Plain PATH lookup
        "python.exe",
        // msys64
        "C:\\msys64\\mingw64\\bin\\python.exe",
    };

    for (const string& path : candidates) {
        DWORD attr = GetFileAttributesA(path.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) continue;

        cout << "  Trying: " << path << "\n";

        string cmd = "\"" + path + "\" -c \"from google import genai; print('OK')\"";
        string out;
        int rc = runAndCapture(cmd, out);
        if (rc == 0 && out.find("OK") != string::npos) {
            return path;
        }
        cout << "    -> google-genai not found here (exit=" << rc << ")\n";
    }
    return "";
}

// ============================================================================
StudyChatbot::StudyChatbot() = default;
StudyChatbot::~StudyChatbot() { shutdown(); }
bool StudyChatbot::isRunning() const { return running; }

// ── buildContextJson ──────────────────────────────────────────────────────────
string StudyChatbot::buildContextJson(const Student* student) {
    if (!student) return "{}";
    ostringstream j;
    j << "{\"studentName\":\"" << jsonEscape(student->name) << "\","
      << "\"dailyHours\":"     << student->dailyHoursAvailable << ","
      << "\"subjects\":[";
    for (int si = 0; si < student->subjectCount; ++si) {
        Subject* sub = student->subjects[si];
        if (si > 0) j << ",";
        time_t now = time(nullptr);
        tm today{};
        tm* tmp = localtime(&now);
        if (tmp) today = *tmp;
        today.tm_hour = 0; today.tm_min = 0; today.tm_sec = 0; today.tm_isdst = -1;
        mktime(&today);
        j << "{\"name\":\"" << jsonEscape(sub->name) << "\","
          << "\"daysUntilExam\":" << sub->daysUntilExam(today) << ","
          << "\"topics\":[";
        for (int ti = 0; ti < sub->topicCount; ++ti) {
            Topic* t = sub->topics[ti];
            if (ti > 0) j << ",";
            j << "{\"name\":\""    << jsonEscape(t->name) << "\","
              << "\"hours\":"      << t->estimatedHours   << ","
              << "\"difficulty\":" << t->difficulty        << ","
              << "\"completed\":"  << (t->completed ? "true" : "false") << "}";
        }
        j << "]}";
    }
    j << "]}";
    return j.str();
}

// ── launch ────────────────────────────────────────────────────────────────────
ChatbotLaunchResult StudyChatbot::launch(const Student* student,
                                          const string& scriptPath) {
    // 1. Find Python with google-genai
    cout << "  Searching for Python with 'google-genai' package...\n";
    string pythonExe = findPython();
    if (pythonExe.empty()) {
        char* up = getenv("USERPROFILE");
        string upStr = up ? up : "C:\\Users\\Ahmed Hesham";
        cout << "\n  Could not find Python with google-genai automatically.\n";
        cout << "  Make sure google-genai is installed:\n";
        cout << "    pip install google-genai\n";
        cout << "  Expected Python at:\n";
        cout << "    " << upStr << "\\AppData\\Local\\Python\\pythoncore-3.14-64\\python.exe\n";
        return ChatbotLaunchResult::PackageMissing;
    }
    cout << "  Found Python: " << pythonExe << "\n";

    // 3. Resolve script path
    string resolvedScript = scriptPath;
    DWORD attr = GetFileAttributesA(resolvedScript.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        // Try same directory as the .exe
        char exePath[MAX_PATH] = {};
        GetModuleFileNameA(nullptr, exePath, MAX_PATH);
        string exeDir(exePath);
        size_t slash = exeDir.find_last_of("\\/");
        if (slash != string::npos)
            resolvedScript = exeDir.substr(0, slash + 1) + scriptPath;
        attr = GetFileAttributesA(resolvedScript.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES)
            return ChatbotLaunchResult::ScriptNotFound;
    }
    cout << "  Script: " << resolvedScript << "\n";

    // 4. Create pipes for stdin/stdout
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hStdinR,  hStdinW;
    HANDLE hStdoutR, hStdoutW;

    if (!CreatePipe(&hStdinR,  &hStdinW,  &sa, 0)) return ChatbotLaunchResult::ProcessError;
    if (!CreatePipe(&hStdoutR, &hStdoutW, &sa, 0)) {
        CloseHandle(hStdinR); CloseHandle(hStdinW);
        return ChatbotLaunchResult::ProcessError;
    }
    SetHandleInformation(hStdinW,  HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(hStdoutR, HANDLE_FLAG_INHERIT, 0);

    // 5. Build command line with full quoted paths
    string cmdLine = "\"" + pythonExe + "\" \"" + resolvedScript + "\"";
    cout << "  Launching: " << cmdLine << "\n";

    STARTUPINFOA si{};
    si.cb         = sizeof(si);
    si.hStdInput  = hStdinR;
    si.hStdOutput = hStdoutW;
    si.hStdError  = hStdoutW;   // merge stderr so Python errors are visible
    si.dwFlags    = STARTF_USESTDHANDLES;

    PROCESS_INFORMATION pi{};
    vector<char> cmdBuf(cmdLine.begin(), cmdLine.end());
    cmdBuf.push_back('\0');

    BOOL ok = CreateProcessA(
        nullptr, cmdBuf.data(),
        nullptr, nullptr,
        TRUE, CREATE_NO_WINDOW,
        nullptr, nullptr,
        &si, &pi
    );

    CloseHandle(hStdinR);
    CloseHandle(hStdoutW);

    if (!ok) {
        DWORD err = GetLastError();
        cerr << "  CreateProcess failed. Win32 error: " << err << "\n";
        CloseHandle(hStdinW);
        CloseHandle(hStdoutR);
        return ChatbotLaunchResult::ProcessError;
    }

    CloseHandle(pi.hThread);
    hChildStdinWrite = fromHandle(hStdinW);
    hChildStdoutRead = fromHandle(hStdoutR);
    hProcess         = fromHandle(pi.hProcess);

    // 6. Send context JSON
    string ctx = buildContextJson(student) + "\n";
    DWORD written;
    WriteFile(toHandle(hChildStdinWrite), ctx.c_str(),
              static_cast<DWORD>(ctx.size()), &written, nullptr);

    // 7. Wait for "READY" (15 seconds), capture output for diagnostics
    cout << "  Waiting for AI assistant to initialise...\n";
    string readyLine, allOutput;
    char ch; DWORD n;
    int polls = 0;

    while (polls < 150) {
        DWORD avail = 0;
        PeekNamedPipe(toHandle(hChildStdoutRead), nullptr, 0, nullptr, &avail, nullptr);
        if (avail > 0) {
            if (ReadFile(toHandle(hChildStdoutRead), &ch, 1, &n, nullptr) && n > 0) {
                if (ch == '\r') continue;
                allOutput += ch;
                if (ch == '\n') {
                    if (readyLine == "READY") { running = true; break; }
                    readyLine.clear();
                } else {
                    readyLine += ch;
                }
            }
        } else {
            DWORD exitCode = STILL_ACTIVE;
            GetExitCodeProcess(toHandle(hProcess), &exitCode);
            if (exitCode != STILL_ACTIVE) {
                cerr << "\n  Python exited early (code " << exitCode << ").\n";
                cerr << "  Output:\n" << allOutput << "\n";
                shutdown();
                return ChatbotLaunchResult::ProcessError;
            }
            Sleep(100);
            polls++;
        }
    }

    if (!running) {
        cerr << "\n  Timed out waiting for READY.\n";
        cerr << "  Output so far:\n" << allOutput << "\n";
        shutdown();
        return ChatbotLaunchResult::ProcessError;
    }

    cout << "  AI assistant ready!\n";
    return ChatbotLaunchResult::Success;
}

// ── writeLine ─────────────────────────────────────────────────────────────────
bool StudyChatbot::writeLine(const string& line) {
    string msg = line + "\n";
    DWORD written;
    return WriteFile(toHandle(hChildStdinWrite),
                     msg.c_str(), static_cast<DWORD>(msg.size()),
                     &written, nullptr) != 0;
}

// ── readUntilSentinel ─────────────────────────────────────────────────────────
string StudyChatbot::readUntilSentinel(const string& sentinel) {
    string result, currentLine;
    char ch; DWORD n;
    while (true) {
        if (!ReadFile(toHandle(hChildStdoutRead), &ch, 1, &n, nullptr) || n == 0) break;
        if (ch == '\r') continue;
        if (ch == '\n') {
            if (currentLine == sentinel) break;
            if (!result.empty()) result += '\n';
            result += currentLine;
            currentLine.clear();
        } else {
            currentLine += ch;
        }
    }
    return result;
}

// ── chat ──────────────────────────────────────────────────────────────────────
string StudyChatbot::chat(const string& userMessage) {
    if (!running) return "";
    if (!writeLine(userMessage)) { running = false; return ""; }
    return readUntilSentinel("<<<END>>>");
}

// ── shutdown ──────────────────────────────────────────────────────────────────
void StudyChatbot::shutdown() {
    if (hChildStdinWrite) {
        writeLine("<<<EXIT>>>");
        CloseHandle(toHandle(hChildStdinWrite));
        hChildStdinWrite = nullptr;
    }
    if (hChildStdoutRead) {
        CloseHandle(toHandle(hChildStdoutRead));
        hChildStdoutRead = nullptr;
    }
    if (hProcess) {
        WaitForSingleObject(toHandle(hProcess), 2000);
        TerminateProcess(toHandle(hProcess), 0);
        CloseHandle(toHandle(hProcess));
        hProcess = nullptr;
    }
    running = false;
}

// ── runInteractiveLoop ────────────────────────────────────────────────────────
void StudyChatbot::runInteractiveLoop() {
    cout << "\n  +=========================================================+\n"
         << "  |        AI STUDY ASSISTANT  (powered by Gemini)          |\n"
         << "  |   Type your question and press Enter.                    |\n"
         << "  |   Commands:  /help  /tips  /motivation  /exit            |\n"
         << "  +=========================================================+\n\n";
    cout << "  AI> How can I help you with your studies today?\n\n";

    while (true) {
        cout << "  You: ";
        cout.flush();
        string input;
        if (!getline(cin, input)) break;

        size_t s = input.find_first_not_of(" \t");
        if (s == string::npos) continue;
        size_t e = input.find_last_not_of(" \t");
        input = input.substr(s, e - s + 1);
        if (input.empty()) continue;

        if (input == "/exit" || input == "exit" || input == "/quit" || input == "quit") {
            cout << "\n  Goodbye! Good luck with your studies!\n\n";
            break;
        }
        if (input == "/help")
            input = "What study techniques do you recommend for memorizing difficult topics?";
        else if (input == "/tips")
            input = "Give me 5 quick tips to improve my study efficiency right now.";
        else if (input == "/motivation")
            input = "I am feeling overwhelmed with studying. Can you motivate me?";

        cout << "\n  AI>  ";
        cout.flush();

        string reply = chat(input);
        if (reply.empty()) {
            cout << "[Connection lost. The AI assistant stopped responding.]\n\n";
            break;
        }

        bool first = true;
        istringstream ss(reply);
        string ln;
        while (getline(ss, ln)) {
            cout << (first ? "" : "       ") << ln << "\n";
            first = false;
        }
        cout << "\n";
    }
}

// ── describeLaunchResult ──────────────────────────────────────────────────────
string StudyChatbot::describeLaunchResult(ChatbotLaunchResult r) {
    switch (r) {
        case ChatbotLaunchResult::Success:
            return "Chatbot launched successfully.";
        case ChatbotLaunchResult::PythonNotFound:
            return "Python not found.";
        case ChatbotLaunchResult::ScriptNotFound:
            return "study_chatbot.py not found next to the .exe file.";
        case ChatbotLaunchResult::ApiKeyMissing:
            return "GEMINI_API_KEY is not set.\n"
                   "     In PowerShell:  $env:GEMINI_API_KEY=\"your-key-here\"\n"
                   "     In CMD:         set GEMINI_API_KEY=your-key-here";
        case ChatbotLaunchResult::PackageMissing:
            return "Could not find Python with 'google-genai' installed.\n"
                   "     Run:  pip install google-genai";
        case ChatbotLaunchResult::ProcessError:
            return "Failed to start Python subprocess. See details above.";
    }
    return "Unknown error.";
}