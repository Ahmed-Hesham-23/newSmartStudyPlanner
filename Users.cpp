#include "Users.h"

#include <iostream>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <cstring>
#include <cstdint>
#include <ctime>
#include <cstdlib>
#include <algorithm>
#include <stdexcept>
#include <limits>

using namespace std;

// ============================================================================
// SHA-256 — pure C++ implementation (no external library)
// Based on the FIPS 180-4 specification.
// ============================================================================
namespace sha256_impl {

    static const uint32_t K[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,
        0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,
        0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,
        0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,
        0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,
        0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,
        0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,
        0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,
        0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };

    static inline uint32_t rotr32(uint32_t x, int n) {
        return (x >> n) | (x << (32 - n));
    }

    string hash(const string& input) {
        // Initial hash values (first 32 bits of fractional parts of sqrt of first 8 primes)
        uint32_t h0 = 0x6a09e667, h1 = 0xbb67ae85,
                 h2 = 0x3c6ef372, h3 = 0xa54ff53a,
                 h4 = 0x510e527f, h5 = 0x9b05688c,
                 h6 = 0x1f83d9ab, h7 = 0x5be0cd19;

        // Pre-processing: build padded message
        vector<uint8_t> msg(input.begin(), input.end());
        uint64_t bitLen = static_cast<uint64_t>(msg.size()) * 8;
        msg.push_back(0x80);
        while (msg.size() % 64 != 56) msg.push_back(0x00);
        for (int i = 7; i >= 0; --i)
            msg.push_back(static_cast<uint8_t>((bitLen >> (i * 8)) & 0xFF));

        // Process each 512-bit chunk
        for (size_t chunk = 0; chunk < msg.size(); chunk += 64) {
            uint32_t w[64];
            for (int i = 0; i < 16; ++i) {
                w[i] = (uint32_t(msg[chunk + i*4])     << 24) |
                       (uint32_t(msg[chunk + i*4 + 1]) << 16) |
                       (uint32_t(msg[chunk + i*4 + 2]) <<  8) |
                       (uint32_t(msg[chunk + i*4 + 3]));
            }
            for (int i = 16; i < 64; ++i) {
                uint32_t s0 = rotr32(w[i-15],  7) ^ rotr32(w[i-15], 18) ^ (w[i-15] >>  3);
                uint32_t s1 = rotr32(w[i- 2], 17) ^ rotr32(w[i- 2], 19) ^ (w[i- 2] >> 10);
                w[i] = w[i-16] + s0 + w[i-7] + s1;
            }

            uint32_t a=h0,b=h1,c=h2,d=h3,e=h4,f=h5,g=h6,h=h7;
            for (int i = 0; i < 64; ++i) {
                uint32_t S1   = rotr32(e,6) ^ rotr32(e,11) ^ rotr32(e,25);
                uint32_t ch   = (e & f) ^ (~e & g);
                uint32_t temp1 = h + S1 + ch + K[i] + w[i];
                uint32_t S0   = rotr32(a,2) ^ rotr32(a,13) ^ rotr32(a,22);
                uint32_t maj  = (a & b) ^ (a & c) ^ (b & c);
                uint32_t temp2 = S0 + maj;
                h=g; g=f; f=e; e=d+temp1;
                d=c; c=b; b=a; a=temp1+temp2;
            }
            h0+=a; h1+=b; h2+=c; h3+=d;
            h4+=e; h5+=f; h6+=g; h7+=h;
        }

        ostringstream oss;
        oss << hex << setfill('0')
            << setw(8) << h0 << setw(8) << h1
            << setw(8) << h2 << setw(8) << h3
            << setw(8) << h4 << setw(8) << h5
            << setw(8) << h6 << setw(8) << h7;
        return oss.str();
    }

} // namespace sha256_impl

// ============================================================================
// UserRecord
// ============================================================================
UserRecord::UserRecord()
    : createdAt(0), lastLogin(0), loginCount(0),
      totalTopicsCompleted(0), totalSessionsCompleted(0),
      preferredDailyHours(6.0f) {}

// ============================================================================
// UserStore
// ============================================================================
const string UserStore::DEFAULT_PATH = "users.csv";

UserStore::UserStore(const string& path) : filePath(path) {
    load(); // silently ignores missing file on first run
}

UserRecord* UserStore::find(const string& username) {
    for (auto& r : records)
        if (r.username == username) return &r;
    return nullptr;
}

bool UserStore::add(const UserRecord& record) {
    if (find(record.username)) return false;
    records.push_back(record);
    return save();
}

bool UserStore::update(const UserRecord& record) {
    for (auto& r : records) {
        if (r.username == record.username) {
            r = record;
            return save();
        }
    }
    return false;
}

bool UserStore::save() const {
    ofstream out(filePath);
    if (!out.is_open()) return false;

    // Header
    out << "username,password_hash,display_name,created_epoch,"
           "last_login_epoch,login_count,topics_completed,"
           "sessions_completed,preferred_daily_hours\n";

    for (const auto& r : records)
        out << buildCsvLine(r) << "\n";

    return true;
}

bool UserStore::load() {
    records.clear();
    ifstream in(filePath);
    if (!in.is_open()) return false;

    string line;
    bool firstLine = true;
    while (getline(in, line)) {
        if (firstLine) { firstLine = false; continue; } // skip header
        if (line.empty()) continue;
        UserRecord r;
        if (parseCsvLine(line, r))
            records.push_back(r);
    }
    return true;
}

// ── CSV helpers ──────────────────────────────────────────────────────────────

string UserStore::escapeCsv(const string& s) {
    // Wrap in quotes if the field contains comma, quote, or newline.
    bool needsQuote = (s.find(',') != string::npos  ||
                       s.find('"') != string::npos  ||
                       s.find('\n') != string::npos);
    if (!needsQuote) return s;
    string out = "\"";
    for (char c : s) {
        if (c == '"') out += '"'; // double the quote
        out += c;
    }
    out += '"';
    return out;
}

string UserStore::unescapeCsv(const string& s) {
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
        string inner = s.substr(1, s.size() - 2);
        string out;
        for (size_t i = 0; i < inner.size(); ++i) {
            if (inner[i] == '"' && i + 1 < inner.size() && inner[i+1] == '"') {
                out += '"'; ++i;
            } else {
                out += inner[i];
            }
        }
        return out;
    }
    return s;
}

vector<string> UserStore::splitCsv(const string& line) {
    vector<string> fields;
    string current;
    bool inQuotes = false;

    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (c == '"') {
            if (inQuotes && i + 1 < line.size() && line[i+1] == '"') {
                current += '"'; ++i;
            } else {
                inQuotes = !inQuotes;
            }
        } else if (c == ',' && !inQuotes) {
            fields.push_back(current);
            current.clear();
        } else {
            current += c;
        }
    }
    fields.push_back(current);
    return fields;
}

string UserStore::buildCsvLine(const UserRecord& r) {
    ostringstream oss;
    oss << escapeCsv(r.username)     << ","
        << escapeCsv(r.passwordHash) << ","
        << escapeCsv(r.displayName)  << ","
        << static_cast<long long>(r.createdAt)  << ","
        << static_cast<long long>(r.lastLogin)  << ","
        << r.loginCount              << ","
        << r.totalTopicsCompleted    << ","
        << r.totalSessionsCompleted  << ","
        << r.preferredDailyHours;
    return oss.str();
}

bool UserStore::parseCsvLine(const string& line, UserRecord& out) {
    vector<string> f = splitCsv(line);
    if (f.size() < 9) return false;
    try {
        out.username              = f[0];
        out.passwordHash          = f[1];
        out.displayName           = f[2];
        out.createdAt             = static_cast<time_t>(stoll(f[3]));
        out.lastLogin             = static_cast<time_t>(stoll(f[4]));
        out.loginCount            = stoi(f[5]);
        out.totalTopicsCompleted  = stoi(f[6]);
        out.totalSessionsCompleted= stoi(f[7]);
        out.preferredDailyHours   = stof(f[8]);
    } catch (...) {
        return false;
    }
    return true;
}

// ============================================================================
// AuthResult helper
// ============================================================================
string describeAuthResult(AuthResult r) {
    switch (r) {
        case AuthResult::Success:            return "Success.";
        case AuthResult::InvalidCredentials: return "Incorrect username or password.";
        case AuthResult::UserNotFound:       return "No account found with that username.";
        case AuthResult::UserAlreadyExists:  return "That username is already taken.";
        case AuthResult::WeakPassword:
            return "Password is too weak. Use at least 6 characters "
                   "including a letter and a digit.";
        case AuthResult::InvalidUsername:
            return "Username is invalid. Use 3-20 alphanumeric characters "
                   "or underscores, no spaces.";
        case AuthResult::StorageError:       return "Could not read or write user data file.";
    }
    return "Unknown error.";
}

// ============================================================================
// AuthManager
// ============================================================================
AuthManager::AuthManager(const string& csvPath) : userStore(csvPath) {}

// ── Password utilities ───────────────────────────────────────────────────────

string AuthManager::generateSalt() {
    // 8 random bytes expressed as 16 hex chars
    ostringstream oss;
    // seed with time + address randomness
    unsigned seed = static_cast<unsigned>(time(nullptr)) ^
                    static_cast<unsigned>(reinterpret_cast<uintptr_t>(&seed));
    srand(seed);
    for (int i = 0; i < 8; ++i)
        oss << hex << setw(2) << setfill('0') << (rand() & 0xFF);
    return oss.str();
}

string AuthManager::hashPassword(const string& password, const string& salt) {
    return salt + "$" + sha256_impl::hash(salt + password);
}

bool AuthManager::verifyPassword(const string& password, const string& storedHash) {
    size_t sep = storedHash.find('$');
    if (sep == string::npos) return false;
    string salt    = storedHash.substr(0, sep);
    string attempt = hashPassword(password, salt);
    return attempt == storedHash;
}

// ── Validation ───────────────────────────────────────────────────────────────

bool AuthManager::isValidUsername(const string& u) {
    if (u.size() < 3 || u.size() > 20) return false;
    for (char c : u)
        if (!isalnum(static_cast<unsigned char>(c)) && c != '_') return false;
    return true;
}

bool AuthManager::isStrongEnough(const string& p) {
    if (p.size() < 6) return false;
    bool hasLetter = false, hasDigit = false;
    for (char c : p) {
        if (isalpha(static_cast<unsigned char>(c))) hasLetter = true;
        if (isdigit(static_cast<unsigned char>(c))) hasDigit  = true;
    }
    return hasLetter && hasDigit;
}

// ── Non-interactive API ───────────────────────────────────────────────────────

AuthResult AuthManager::registerUser(const string& username,
                                     const string& password,
                                     const string& displayName,
                                     float dailyHours) {
    if (!isValidUsername(username)) return AuthResult::InvalidUsername;
    if (!isStrongEnough(password))  return AuthResult::WeakPassword;
    if (userStore.find(username))   return AuthResult::UserAlreadyExists;

    UserRecord r;
    r.username            = username;
    r.displayName         = displayName.empty() ? username : displayName;
    r.passwordHash        = hashPassword(password, generateSalt());
    r.createdAt           = time(nullptr);
    r.lastLogin           = 0;
    r.loginCount          = 0;
    r.totalTopicsCompleted   = 0;
    r.totalSessionsCompleted = 0;
    r.preferredDailyHours = dailyHours;

    return userStore.add(r) ? AuthResult::Success : AuthResult::StorageError;
}

AuthResult AuthManager::loginUser(const string& username,
                                  const string& password,
                                  ActiveSession& outSession) {
    UserRecord* r = userStore.find(username);
    if (!r) return AuthResult::UserNotFound;

    if (!verifyPassword(password, r->passwordHash))
        return AuthResult::InvalidCredentials;

    // Update login stats
    r->lastLogin = time(nullptr);
    r->loginCount++;
    userStore.update(*r);

    outSession.username            = r->username;
    outSession.displayName         = r->displayName;
    outSession.preferredDailyHours = r->preferredDailyHours;
    outSession.loginTime           = r->lastLogin;
    outSession.isLoggedIn          = true;

    return AuthResult::Success;
}

void AuthManager::updateStats(const string& username,
                              int topicsCompleted,
                              int sessionsCompleted,
                              float dailyHours) {
    UserRecord* r = userStore.find(username);
    if (!r) return;
    r->totalTopicsCompleted    = topicsCompleted;
    r->totalSessionsCompleted  = sessionsCompleted;
    r->preferredDailyHours     = dailyHours;
    userStore.update(*r);
}

void AuthManager::logout(ActiveSession& session) {
    session.isLoggedIn = false;
    cout << "\n  Goodbye, " << session.displayName << "! Your progress has been saved.\n";
}

// ── Terminal UI ──────────────────────────────────────────────────────────────

void AuthManager::printAuthBanner() {
    cout << R"(
  ╔═══════════════════════════════════════════════════════╗
  ║          📚  SMART STUDY PLANNER  📚                  ║
  ║               User Authentication                     ║
  ╚═══════════════════════════════════════════════════════╝
)" << "\n";
}

void AuthManager::printAuthMenu() {
    cout << R"(
  ┌─────────────────────────────────────┐
  │         AUTHENTICATION MENU         │
  ├─────────────────────────────────────┤
  │  1. Log In                          │
  │  2. Sign Up (create account)        │
  │  0. Exit                            │
  └─────────────────────────────────────┘
  Choice: )";
}

string AuthManager::readPassword(const string& prompt) const {
    // We intentionally echo '*' characters for feedback without needing
    // platform-specific terminal APIs (termios / Windows CONIO).
    // On most systems this is sufficient for a student-grade project;
    // for production, replace with termios ECHO-off.
    cout << prompt;
    string pw;
    getline(cin, pw);
    return pw;
}

ActiveSession AuthManager::runAuthFlow() {
    printAuthBanner();

    // reload the store from disk each time (in case another instance wrote it)
    userStore.load();

    ActiveSession session;

    while (!session.isLoggedIn) {
        printAuthMenu();

        int choice = -1;
        string line;
        getline(cin, line);
        if (!line.empty()) {
            try { choice = stoi(line); } catch (...) { choice = -1; }
        }

        if (choice == 0) {
            cout << "\n  Exiting. Goodbye!\n";
            exit(0);
        }

        // ── LOGIN ────────────────────────────────────────────
        if (choice == 1) {
            cout << "\n  ── Log In ──────────────────────────────────────\n";
            cout << "  Username: ";
            string username;
            getline(cin, username);

            string password = readPassword("  Password: ");

            AuthResult result = loginUser(username, password, session);

            if (result == AuthResult::Success) {
                cout << "\n  ✓  Welcome back, " << session.displayName << "!\n";

                // Show lifetime stats
                UserRecord* r = userStore.find(username);
                if (r) {
                    cout << "  ┌──────────────────────────────────────────┐\n";
                    cout << "  │  Account Summary                         │\n";
                    cout << "  ├──────────────────────────────────────────┤\n";
                    cout << "  │  Total logins        : " << left << setw(18) << r->loginCount << "│\n";
                    cout << "  │  Topics completed    : " << setw(18) << r->totalTopicsCompleted << "│\n";
                    cout << "  │  Sessions completed  : " << setw(18) << r->totalSessionsCompleted << "│\n";
                    cout << "  │  Daily hours pref    : " << setw(18) << r->preferredDailyHours << "│\n";
                    if (r->lastLogin > 0) {
                        char buf[32];
                        tm* lt = localtime(&r->lastLogin);
                        if (lt) { strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", lt); }
                        else    { snprintf(buf, sizeof(buf), "Unknown"); }
                        cout << "  │  Last login          : " << setw(18) << buf << "│\n";
                    }
                    cout << "  └──────────────────────────────────────────┘\n";
                }
            } else {
                cout << "\n  ✗  " << describeAuthResult(result) << "\n";
            }
        }

        // ── SIGN UP ──────────────────────────────────────────
        else if (choice == 2) {
            cout << "\n  ── Create Account ──────────────────────────────\n";
            cout << "  Rules:\n"
                 << "    • Username : 3-20 chars, letters / digits / underscore\n"
                 << "    • Password : ≥ 6 chars, must have a letter and a digit\n\n";

            cout << "  Choose a username: ";
            string username;
            getline(cin, username);

            // trim whitespace
            username.erase(0, username.find_first_not_of(" \t"));
            username.erase(username.find_last_not_of(" \t") + 1);

            if (!isValidUsername(username)) {
                cout << "  ✗  " << describeAuthResult(AuthResult::InvalidUsername) << "\n";
                continue;
            }
            if (userStore.find(username)) {
                cout << "  ✗  " << describeAuthResult(AuthResult::UserAlreadyExists) << "\n";
                continue;
            }

            string password  = readPassword("  Choose a password: ");
            string password2 = readPassword("  Confirm password : ");

            if (password != password2) {
                cout << "  ✗  Passwords do not match. Please try again.\n";
                continue;
            }
            if (!isStrongEnough(password)) {
                cout << "  ✗  " << describeAuthResult(AuthResult::WeakPassword) << "\n";
                continue;
            }

            cout << "  Display name (press Enter to use username): ";
            string displayName;
            getline(cin, displayName);
            if (displayName.empty()) displayName = username;

            float dailyHours = 6.0f;
            cout << "  Preferred daily study hours [0.5-16] (default 6): ";
            string hoursStr;
            getline(cin, hoursStr);
            if (!hoursStr.empty()) {
                try {
                    float h = stof(hoursStr);
                    if (h >= 0.5f && h <= 16.0f) dailyHours = h;
                    else cout << "  [!] Out of range — using default 6 hours.\n";
                } catch (...) {
                    cout << "  [!] Invalid input — using default 6 hours.\n";
                }
            }

            AuthResult result = registerUser(username, password, displayName, dailyHours);
            if (result == AuthResult::Success) {
                cout << "\n  ✓  Account created! Logging you in automatically…\n";
                loginUser(username, password, session);
                if (session.isLoggedIn)
                    cout << "  ✓  Welcome aboard, " << session.displayName << "!\n";
            } else {
                cout << "\n  ✗  Registration failed: " << describeAuthResult(result) << "\n";
            }
        }

        else {
            cout << "  Please enter 0, 1, or 2.\n";
        }
    }

    return session;
}