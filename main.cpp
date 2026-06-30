// ============================================================================
// main.cpp  —  Smart Study Planner  (HTTP-GUI edition)
//
// Boot sequence:
//   1. Auth  (terminal — login / register)
//   2. HTTP server starts on port 8765 (serves the full web GUI)
//   3. Setup wizard is completed IN the browser (POST /api/setup)
//   4. main() blocks until the user closes the app (Ctrl-C or browser logout)
//
// The old terminal menu is kept as a fallback (--terminal flag).
// ============================================================================

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00 // Require Windows 10 (fixes cpp-httplib error)
#endif

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "Classes.h"
#include "Users.h"
#include "Chatbot.h"
#include "HttpServer.h"

#include <iostream>
#include <string>
#include <vector>
#include <limits>
#include <iomanip>
#include <ctime>
#include <cstring>
#include <stdexcept>
#include <windows.h>
#include <shellapi.h>  // Added for ShellExecuteA

using namespace std;

// ── Date helpers ─────────────────────────────────────────────────────────────

static tm todayMidnight() {
    time_t now = time(nullptr);
    tm t{};
    tm* tmp = localtime(&now);
    if (tmp) t = *tmp;
    t.tm_hour = 0; t.tm_min = 0; t.tm_sec = 0; t.tm_isdst = -1;
    mktime(&t);
    return t;
}

static tm daysFrom(const tm& base, int daysAhead) {
    tm result = base;
    result.tm_mday += daysAhead;
    result.tm_isdst = -1;
    mktime(&result);
    return result;
}

static string fmtDate(tm t) {
    char buf[16];
    strftime(buf, sizeof(buf), "%Y-%m-%d", &t);
    return buf;
}

// ── Input helpers ─────────────────────────────────────────────────────────────

static void clearBuf() {
    cin.clear();
    cin.ignore(numeric_limits<streamsize>::max(), '\n');
}

static int getInt(const string& prompt,
                  int minVal = numeric_limits<int>::min(),
                  int maxVal = numeric_limits<int>::max()) {
    int v;
    while (true) {
        if (!prompt.empty()) cout << prompt;
        if (cin >> v && v >= minVal && v <= maxVal) { clearBuf(); return v; }
        cout << "  [!] Please enter a whole number";
        if (minVal != numeric_limits<int>::min() || maxVal != numeric_limits<int>::max())
            cout << " between " << minVal << " and " << maxVal;
        cout << ".\n";
        clearBuf();
    }
}

static float getFloat(const string& prompt, float minVal, float maxVal) {
    float v;
    while (true) {
        if (!prompt.empty()) cout << prompt;
        if (cin >> v && v >= minVal && v <= maxVal) { clearBuf(); return v; }
        cout << "  [!] Please enter a number between " << minVal << " and " << maxVal << ".\n";
        clearBuf();
    }
}

static string getLine(const string& prompt) {
    string s;
    while (true) {
        cout << prompt;
        getline(cin, s);
        if (!s.empty()) return s;
        cout << "  [!] Input cannot be empty.\n";
    }
}

// ── Fallback terminal setup wizard ───────────────────────────────────────────

static Student* collectStudentData(const tm& todayDate, const ActiveSession& session) {
    cout << "\n  ══════════════════════════════════════════════\n"
         << "   SETUP WIZARD – Enter Your Study Plan Data\n"
         << "  ══════════════════════════════════════════════\n\n";

    string studentName = session.displayName;
    cout << "\nWelcome, " << studentName << "!\n";

    cout << "  Daily study hours available [0.5-16] "
         << "(your saved preference: " << session.preferredDailyHours << "): ";
    string hoursInput;
    getline(cin, hoursInput);
    float dailyHours = session.preferredDailyHours;
    if (!hoursInput.empty()) {
        try {
            float h = stof(hoursInput);
            if (h >= 0.5f && h <= 16.0f) dailyHours = h;
            else cout << "  [!] Out of range — using " << dailyHours << " h\n";
        } catch (...) {
            cout << "  [!] Invalid — using " << dailyHours << " h\n";
        }
    }

    Student* student = new Student(1, studentName, dailyHours);
    cout << "  v  Welcome, " << studentName << "! Budget: " << dailyHours << " h/day\n";

    int numSubjects = getInt("\n  How many subjects do you have? [1-10]: ", 1, 10);
    int globalTopicId = 1, globalSubjectId = 101;

    for (int si = 0; si < numSubjects; si++) {
        cout << "\n  ── Subject " << (si+1) << " of " << numSubjects << " ──\n";

        string subName = getLine("  Subject name: ");
        int daysToExam = getInt("  Days until exam [1-365]: ", 1, 365);
        tm examDate = daysFrom(todayDate, daysToExam);

        Subject* sub = new Subject(globalSubjectId, subName, examDate);
        cout << "  Exam date: " << fmtDate(examDate) << "\n";

        int numTopics = getInt("  How many topics? [1-20]: ", 1, 20);
        vector<Topic*> addedTopics;

        for (int ti = 0; ti < numTopics; ti++) {
            cout << "\n    Topic " << (ti+1) << " of " << numTopics << ":\n";
            string topicName = getLine("      Name: ");
            int  diff = getInt("      Difficulty (1-5): ", 1, 5);
            float hrs = getFloat("      Estimated hours [0.5-20]: ", 0.5f, 20.0f);

            Topic* t = new Topic(globalTopicId, topicName, diff, hrs, globalSubjectId);
            cout << "      -> Topic ID: " << globalTopicId << "\n";
            sub->addTopic(t);
            addedTopics.push_back(t);
            ++globalTopicId;
        }

        cout << "\n  Add prerequisites? (y/n): ";
        char wantPrereqs;
        cin >> wantPrereqs;
        clearBuf();

        while (wantPrereqs == 'y' || wantPrereqs == 'Y') {
            int tid    = getInt("    Topic ID with prerequisite: ");
            int prereq = getInt("    Prerequisite Topic ID: ");

            if (tid == prereq) {
                cout << "    x  A topic cannot be its own prerequisite.\n";
            } else {
                bool found = false;
                for (Topic* t : addedTopics) {
                    if (t->id == tid) {
                        bool prereqOk = false;
                        for (int xi = 0; xi < student->subjectCount; xi++)
                            if (student->subjects[xi]->findTopic(prereq)) { prereqOk = true; break; }
                        for (Topic* p : addedTopics)
                            if (p->id == prereq) { prereqOk = true; break; }

                        if (prereqOk) {
                            t->addPrerequisite(prereq);
                            cout << "    v  Topic " << tid << " now requires " << prereq << " first.\n";
                        } else {
                            cout << "    x  Prerequisite Topic ID " << prereq << " not found.\n";
                        }
                        found = true;
                        break;
                    }
                }
                if (!found) cout << "    x  Topic ID " << tid << " not found.\n";
            }

            cout << "  Add another? (y/n): ";
            cin >> wantPrereqs; clearBuf();
        }

        student->addSubject(sub);
        ++globalSubjectId;
    }

    return student;
}

// ── Integration test (option 9-t in terminal mode) ────────────────────────────

static void runIntegrationTest(PlannerEngine& engine, Student* student, const tm& todayDate) {
    cout << "\n  ── INTEGRATION TEST ──\n";

    for (int si = 0; si < student->subjectCount; si++)
        for (int ti = 0; ti < student->subjects[si]->topicCount; ti++)
            student->subjects[si]->topics[ti]->completed = false;

    try { engine.buildPlan(todayDate); } catch (const exception& e) { cerr << e.what() << "\n"; return; }
    int baselineDays = engine.getTotalDays();
    cout << "  Baseline: " << baselineDays << " day(s)\n";

    int marked = 0;
    for (int si = 0; si < student->subjectCount && marked < 3; si++)
        for (int ti = 0; ti < student->subjects[si]->topicCount && marked < 3; ti++) {
            Topic* t = student->subjects[si]->topics[ti];
            if (!t->completed) {
                CompletionResult r = engine.markTopicDone(t->id, todayDate);
                if (PlannerEngine::isAccepted(r)) marked++;
            }
        }

    int newDays = engine.getTotalDays();
    cout << "  Days before: " << baselineDays << "  after: " << newDays << "\n";
    cout << (newDays <= baselineDays ? "  v TEST PASSED\n" : "  x TEST FAILED\n");

    for (int si = 0; si < student->subjectCount; si++)
        for (int ti = 0; ti < student->subjects[si]->topicCount; ti++)
            student->subjects[si]->topics[ti]->completed = false;
    engine.buildPlan(todayDate);
    cout << "  v State restored.\n";
}

// ── Account info (terminal mode only) ─────────────────────────────────────────

static void showAccountInfo(const ActiveSession& session, AuthManager& auth, Student* student) {
    UserRecord* r = auth.store().find(session.username);
    if (!r) { cout << "  [!] User record not found.\n"; return; }

    int doneTopics = 0;
    if (student) {
        for (int si = 0; si < student->subjectCount; si++)
            for (int ti = 0; ti < student->subjects[si]->topicCount; ti++)
                if (student->subjects[si]->topics[ti]->completed) doneTopics++;
    }

    char created[32], lastLogin[32];
    if (tm* ct = localtime(&r->createdAt)) strftime(created, sizeof(created), "%Y-%m-%d %H:%M", ct);
    else snprintf(created, sizeof(created), "Unknown");

    if (r->lastLogin > 0) {
        if (tm* lt = localtime(&r->lastLogin)) strftime(lastLogin, sizeof(lastLogin), "%Y-%m-%d %H:%M", lt);
        else snprintf(lastLogin, sizeof(lastLogin), "Unknown");
    } else snprintf(lastLogin, sizeof(lastLogin), "First session");

    cout << "\n  ╔══════════════════════════════════════════════╗\n"
         << "  ║           ACCOUNT INFORMATION                ║\n"
         << "  ╠══════════════════════════════════════════════╣\n"
         << "  ║  Username        : " << left << setw(26) << r->username    << "║\n"
         << "  ║  Display name    : " << setw(26) << r->displayName         << "║\n"
         << "  ║  Account created : " << setw(26) << created                << "║\n"
         << "  ║  Last login      : " << setw(26) << lastLogin              << "║\n"
         << "  ║  Topics done     : " << setw(26) << doneTopics             << "║\n"
         << "  ║  Sessions done   : " << setw(26) << r->totalSessionsCompleted << "║\n"
         << "  ╚══════════════════════════════════════════════╝\n";
}

// ── Open a URL in the default browser ────────────────────────────────────────

static void openBrowser(const string& url) {
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// ════════════════════════════════════════════════════════════════════════════
// main
// ════════════════════════════════════════════════════════════════════════════

int main(int argc, char* argv[]) {

    // Check for --terminal flag (falls back to old menu-driven flow)
    bool terminalMode = false;
    for (int i = 1; i < argc; i++)
        if (string(argv[i]) == "--terminal") terminalMode = true;

    // ── 1. Auth ──────────────────────────────────────────────────────────────
    // Auth is now handled entirely in the browser GUI via /api/login and /api/register.
    // We just initialise the AuthManager and create an empty session here.
    AuthManager auth("users.csv");
    ActiveSession session;   // isLoggedIn = false — GUI will handle login

    // Raw pointers kept as references so the HTTP server can read them after
    // setup is completed asynchronously through the browser GUI.
    Student* student = nullptr;
    PlannerEngine* engine  = nullptr;
    StudyChatbot   chatbot;

    tm todayDate = todayMidnight();
    cout << "  Today: " << fmtDate(todayDate) << "\n";

    // ── 2. Decide mode ───────────────────────────────────────────────────────
    if (terminalMode) {
        // ── TERMINAL FALLBACK MODE ──────────────────────────────────────────
        cout << "\n  [Terminal mode: --terminal flag detected]\n";
        // In terminal mode, run the console auth flow
        session = auth.runAuthFlow();
        student = collectStudentData(todayDate, session);
        engine  = new PlannerEngine(student);

        cout << "\n  Building initial study plan...\n";
        try { engine->buildPlan(todayDate); engine->displayPlan(); }
        catch (const exception& e) { cerr << "  x " << e.what() << "\n"; }

        cout << R"(
  ╔══════════════════════════════════════════════════════╗
  ║           SMART STUDY PLANNER  (terminal mode)       ║
  ╚══════════════════════════════════════════════════════╝
)";
        int choice = -1;
        while (choice != 0) {
            cout << R"(
  ┌─────────────────────────────────────────────┐
  │  1 Build/Rebuild Plan    6 Session Detail   │
  │  2 Plan (forward)        7 Mark Topic Done  │
  │  3 Plan (reverse)        8 Session Actions  │
  │  4 Dependency Graph      9 Stats/Audit/Save │
  │  5 All Summaries        10 Account Info     │
  │  11 AI Chat              0 Exit             │
  └─────────────────────────────────────────────┘
  Choice: )";
            choice = getInt("", 0, 11);

            switch (choice) {
            case 1:
                try { engine->buildPlan(todayDate); engine->displayPlan(); }
                catch (const exception& e) { cerr << "  x " << e.what() << "\n"; }
                break;
            case 2: engine->displayPlan();     break;
            case 3: engine->displayReverse();  break;
            case 4: engine->displayGraph();    break;
            case 5: engine->displayAllSummaries(); break;
            case 6: {
                engine->displayAllSummaries();
                int sid = getInt("\n  Session ID: ", 1);
                engine->displaySessionDetail(sid);
                break;
            }
            case 7: {
                int tid = getInt("\n  Topic ID to mark done: ", 1);
                CompletionResult cr = engine->markTopicDone(tid, todayDate);
                cout << "  " << PlannerEngine::describeCompletionResult(cr) << "\n";
                if (PlannerEngine::isAccepted(cr)) {
                    int done = 0;
                    for (int si = 0; si < student->subjectCount; si++)
                        for (int ti = 0; ti < student->subjects[si]->topicCount; ti++)
                            if (student->subjects[si]->topics[ti]->completed) done++;
                    auth.updateStats(session.username, done, -1, student->dailyHoursAvailable);
                    engine->displayPlan();
                }
                break;
            }
            case 8: {
                engine->displayAllSummaries();
                int sid = getInt("\n  Session ID: ", 1);
                cout << "  (s)tart  (c)omplete  (n)ote\n  Action: ";
                char action; cin >> action; clearBuf();
                tm now = todayMidnight();
                if (action=='s'||action=='S') {
                    try { engine->startSession(sid, now); cout << "  v Session started.\n"; }
                    catch (const exception& e) { cerr << "  x " << e.what() << "\n"; }
                } else if (action=='c'||action=='C') {
                    float hrs = getFloat("  Actual hours [0-24]: ", 0, 24);
                    int focus = getInt("  Focus score [0-100]: ", 0, 100);
                    try {
                        engine->completeSession(sid, now, hrs, focus);
                        cout << "  v Session completed.\n";
                        UserRecord* rec = auth.store().find(session.username);
                        if (rec) { rec->totalSessionsCompleted++; auth.store().update(*rec); }
                    } catch (const exception& e) { cerr << "  x " << e.what() << "\n"; }
                } else if (action=='n'||action=='N') {
                    string note = getLine("  Note: ");
                    engine->addSessionNote(sid, now, note);
                    cout << "  v Note added.\n";
                }
                break;
            }
            case 9: {
                cout << "  (t)est  (a)udit+stats  (s)ave  (l)oad\n  Action: ";
                char action; cin >> action; clearBuf();
                if (action=='t'||action=='T') runIntegrationTest(*engine, student, todayDate);
                else if (action=='a'||action=='A') { engine->auditMissedSessions(todayDate); engine->displayStats(); }
                else if (action=='s'||action=='S') {
                    string path = session.username + "_plan.dat";
                    cout << "  Save path [" << path << "]: ";
                    string p; getline(cin, p);
                    if (!p.empty()) path = p;
                    cout << (engine->saveToFile(path) ? "  v Saved.\n" : "  x Save failed.\n");
                } else if (action=='l'||action=='L') {
                    string path = session.username + "_plan.dat";
                    cout << "  Load path [" << path << "]: ";
                    string p; getline(cin, p);
                    if (!p.empty()) path = p;
                    if (engine->loadFromFile(path)) { cout << "  v Loaded.\n"; engine->displayPlan(); }
                    else cout << "  x Load failed.\n";
                }
                break;
            }
            case 10: showAccountInfo(session, auth, student); break;
            case 11: {
                if (!chatbot.isRunning()) {
                    ChatbotLaunchResult lr = chatbot.launch(student, "study_chatbot.py");
                    if (lr != ChatbotLaunchResult::Success) {
                        cerr << "  x " << StudyChatbot::describeLaunchResult(lr) << "\n"; break;
                    }
                }
                chatbot.runInteractiveLoop();
                break;
            }
            case 0: auth.logout(session); break;
            }
        }

        delete engine;
        delete student;
        return 0;
    }

    // ── GUI MODE (default) ────────────────────────────────────────────────────

    // Start HTTP server — passes raw pointer-references so the setup endpoint
    // can write into student/engine after the browser completes the wizard.
    HttpServer server(student, engine, chatbot, auth, session);

    const int PORT = 8765;
    if (!server.start(PORT)) {
        cerr << "\n  x  Could not bind to port " << PORT
             << ".\n  Is another instance already running?\n"
             << "  Try: --terminal for the old text menu.\n";
        return 1;
    }

    const string url = "http://localhost:" + to_string(PORT);
    cout << "\n"
         << "  ╔═══════════════════════════════════════════════════════╗\n"
         << "  ║         SMART STUDY PLANNER  —  GUI Mode              ║\n"
         << "  ╠═══════════════════════════════════════════════════════╣\n"
         << "  ║  Server  : " << left << setw(44) << url              << "║\n"
         << "  ║  User    : " << setw(44) << session.displayName       << "║\n"
         << "  ╚═══════════════════════════════════════════════════════╝\n"
         << "\n  Opening browser...\n"
         << "  (Press Ctrl-C to quit)\n\n";

    // Give the server a moment to fully bind before opening the browser
    Sleep(400);
    openBrowser(url);

    // Block forever — the HTTP server runs on a background thread.
    // Ctrl-C (or killing the process) is the exit path in GUI mode.
    while (true) {
        Sleep(1000);
        // Watchdog: if the HTTP server thread crashed, exit cleanly.
        if (!server.isRunning()) break;
    }

    server.stop();
    if (engine)  delete engine;
    if (student) delete student;
    return 0;
}