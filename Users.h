#pragma once

#include <string>
#include <vector>
#include <ctime>

// ============================================================================
// Users.h  —  User authentication layer for Smart Study Planner
//
// Architecture:
//   UserRecord   — one row in users.csv
//   UserStore    — CSV-backed persistence (load / save / lookup)
//   AuthManager  — login / register / session façade used by main()
//
// Password security:
//   Passwords are never stored in plain text.
//   We use SHA-256 (pure-C++ implementation, no external lib required)
//   with a random 8-byte hex salt prepended before hashing.
//   Stored format: "<salt>$<sha256hex>"
//
// CSV columns  (users.csv):
//   username, salt$hash, display_name, created_epoch,
//   last_login_epoch, login_count, total_topics_completed,
//   total_sessions_completed, preferred_daily_hours
// ============================================================================

// ── SHA-256 (pure C++ — no OpenSSL headers needed) ─────────────────────────
namespace sha256_impl {
    std::string hash(const std::string& input);
}

// ── Data record ─────────────────────────────────────────────────────────────
struct UserRecord {
    std::string username;           // unique, used as primary key in CSV
    std::string passwordHash;       // "salt$sha256hex"
    std::string displayName;        // friendly display name
    std::time_t createdAt;          // unix epoch of account creation
    std::time_t lastLogin;          // unix epoch of most recent login  (0 = never)
    int         loginCount;         // total successful logins
    int         totalTopicsCompleted;
    int         totalSessionsCompleted;
    float       preferredDailyHours; // default daily budget on next setup

    UserRecord();
};

// ── CSV store ────────────────────────────────────────────────────────────────
class UserStore {
public:
    static const std::string DEFAULT_PATH; // "users.csv"

    explicit UserStore(const std::string& filePath = DEFAULT_PATH);

    // Returns nullptr if username not found.
    UserRecord* find(const std::string& username);

    // Appends a new record. Returns false if username already exists.
    bool add(const UserRecord& record);

    // Overwrites the existing record matching record.username.
    // Returns false if the username does not exist.
    bool update(const UserRecord& record);

    // Persist current state to disk. Called automatically by add/update.
    bool save() const;

    // Reload from disk (clears in-memory records first).
    bool load();

    int userCount() const { return static_cast<int>(records.size()); }
    const std::vector<UserRecord>& allRecords() const { return records; }

private:
    std::string filePath;
    std::vector<UserRecord> records;

    // CSV helpers
    static std::string escapeCsv(const std::string& s);
    static std::string unescapeCsv(const std::string& s);
    static std::vector<std::string> splitCsv(const std::string& line);
    static std::string buildCsvLine(const UserRecord& r);
    static bool parseCsvLine(const std::string& line, UserRecord& out);
};

// ── Auth result codes ────────────────────────────────────────────────────────
enum class AuthResult {
    Success,
    InvalidCredentials,   // wrong password
    UserNotFound,
    UserAlreadyExists,
    WeakPassword,         // password too short / fails policy
    InvalidUsername,      // empty or contains illegal characters
    StorageError          // could not read/write CSV
};

std::string describeAuthResult(AuthResult r);

// ── Session handle returned after a successful login ─────────────────────────
struct ActiveSession {
    std::string  username;
    std::string  displayName;
    float        preferredDailyHours;
    std::time_t  loginTime;
    bool         isLoggedIn;

    ActiveSession() : preferredDailyHours(6.0f), loginTime(0), isLoggedIn(false) {}
};

// ── High-level auth façade used by main() ────────────────────────────────────
class AuthManager {
public:
    explicit AuthManager(const std::string& csvPath = UserStore::DEFAULT_PATH);

    // Interactive terminal UI  — returns an ActiveSession on success.
    // Loops until the user successfully logs in or registers.
    ActiveSession runAuthFlow();

    // Called by the planner engine when stats change so they persist.
    void updateStats(const std::string& username,
                     int topicsCompleted,
                     int sessionsCompleted,
                     float dailyHours);

    void logout(ActiveSession& session);

    // Non-interactive helpers (useful for tests / direct calls)
    AuthResult registerUser(const std::string& username,
                            const std::string& password,
                            const std::string& displayName,
                            float dailyHours);

    AuthResult loginUser(const std::string& username,
                         const std::string& password,
                         ActiveSession& outSession);

    UserStore& store() { return userStore; }

private:
    UserStore userStore;

    // Password hashing
    static std::string generateSalt();
    static std::string hashPassword(const std::string& password,
                                    const std::string& salt);
    static bool verifyPassword(const std::string& password,
                               const std::string& storedHash);

    // Input validation
    static bool isValidUsername(const std::string& u);
    static bool isStrongEnough(const std::string& p);

    // Terminal UI helpers
    static void printAuthBanner();
    static void printAuthMenu();
    std::string readPassword(const std::string& prompt) const;
};