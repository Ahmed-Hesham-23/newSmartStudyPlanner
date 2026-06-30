#pragma once

#include <iostream>
#include <fstream>
#include <string>
#include <vector>
#include <queue>
#include <ctime>
#include <functional>
#include <unordered_map>
#include <set>
#include <stdexcept>

using namespace std;

// ============================================================================
// 1. FORWARD DECLARATIONS, ENUMS & BASIC STRUCTS (From Topic & Session Management)
// ============================================================================

class Subject;
class Student;

enum class SessionStatus {
    Planned,     // Default — scheduled but not yet started
    InProgress,  // Student has started this session today
    Completed,   // All topics in session are done
    Missed       // Session date passed without completion
};

enum class SessionType {
    Regular,     // Normal daily study
    Revision,    // Re-studying already completed topics
    Exam         // Final review session before an exam
};

struct SessionNote {
    tm timestamp;
    string text;

    SessionNote(const tm &ts, const string &t)
        : timestamp(ts), text(t) {}
};

// ============================================================================
// 2. CLASS: Topic
// ============================================================================
class Topic {
public:
    int id;
    string name;
    int difficulty;      // 1 (easy) ----- 5 (hard); clamped in constructor
    float priority;      // computed; lower = more urgent in MinHeap
    float estimatedHours; // FIX 8/11: float so fractional hours survive round-trip
    bool completed;
    int subjectId;

    // raw prerequisite-id array
    int* prereqIds;
    int prereqCount;
    int prereqCapacity;

    // FIX 8: estimatedHours changed to float; clamped to [0.5, 20] in body.
    // FIX 9: difficulty clamped to [1, 5] in body.
    Topic(int id, const string& name, int difficulty, float estimatedHours, int subjectId);
    Topic(const Topic& o);
    Topic& operator=(const Topic& o);
    ~Topic();

    float calculatePriority(int daysUntilExam, int completedPrereqs) const;

    // FIX 6: rejects duplicate prereq ids (silently skips).
    // FIX 7: rejects self-referencing prereq (id == prereqId).
    void addPrerequisite(int prereqId);
    void print() const;

private:
    void copyFrom(const Topic& o);
    void freeArr();
};

// ============================================================================
// 3. CLASS: StudySessionManager
// ============================================================================
class StudySessionManager {
public:
    friend struct DailySession;
    StudySessionManager(int sessionId, const tm &date, float plannedHours, SessionType type = SessionType::Regular);
    ~StudySessionManager();

    StudySessionManager(const StudySessionManager &) = delete;
    StudySessionManager &operator=(const StudySessionManager &) = delete;

    void registerTopic(Topic *topic);

    // INVARIANT: call this only after PlannerEngine::markTopicDone has
    // validated all prerequisites and set topic->completed = true.
    // This method updates per-session tracking arrays only; it does NOT
    // re-check prerequisites and does NOT set Topic::completed itself.
    // Calling this directly from outside PlannerEngine bypasses the prereq
    // gate entirely — do not do that.
    bool markTopicDone(int topicId, const tm &completionTime);

    void startSession(const tm &startTime);

    // FIX 2: completeSession now rejects the call when not all topics are
    // finished. Caller receives a runtime_error describing which topics remain.
    void completeSession(const tm &endTime, float actualHours, int focusScore);
    void markMissed();

    // Reverts a topic that was previously marked done back to not-done.
    // If the session had already been auto-completed because of this topic,
    // the session drops back to InProgress so it can be re-completed later.
    void undoTopic(int topicId);

    // Reverts the session's status one step back (Completed -> InProgress,
    // InProgress -> Planned, Missed -> Planned). No-op if already Planned.
    void revertStatus();

    // Used by plan deserialization to restore a session's runtime state
    // (status / actualHours / focusScore) exactly as it was when saved.
    void restoreState(SessionStatus st, float actualHrs, int focus);
    void addNote(const tm &timestamp, const string &text);
    void setPlannedBreaks(int breakCount, int minutesPerBreak);
    void recordActualBreak(int durationMinutes);

    int getSessionId() const { return sessionId; }
    tm getDate() const { return date; }
    SessionStatus getStatus() const { return status; }
    SessionType getType() const { return type; }
    float getPlannedHours() const { return plannedHours; }
    float getActualHours() const { return actualHours; }
    int getFocusScore() const { return focusScore; } // 0-100
    int getTopicCount() const { return topicCount; }
    int getCompletedCount() const;

    float getAllocatedHours(int topicId) const; // FIX 11: float
    bool hasTopic(int topicId) const;
    void setRequiredForCompletion(int topicId, bool required);

    float completionRatio() const;
    bool allTopicsDone() const;
    bool isMissed(const tm &today) const;
    float efficiencyRatio() const;

    void printSummary() const;
    void printDetailed() const;
    static void printTime(const tm &t);

private:
    int sessionId;
    tm date;
    SessionStatus status;
    SessionType type;

    float plannedHours;  // FIX 11: float
    float actualHours;
    tm startTime;
    tm endTime;
    bool startRecorded;
    bool endRecorded;

    int focusScore; // 0-100

    Topic **topics;
    bool *topicDone;
    tm *topicDoneTime;
    float *allocatedHours; // FIX 11: float
    bool *requiredForCompletion; // false when this topic's remaining hours continue in another session
    int topicCount;
    int topicCapacity;

    SessionNote **notes;
    int noteCount;
    int noteCapacity;

    int plannedBreaks;
    int minutesPerBreak;
    int actualBreakMinutes;

    void growTopics();
    void growNotes();
    int indexOfTopic(int topicId) const;

    static string statusToString(SessionStatus s);
    static string typeToString(SessionType t);

public:
    void registerTopic(Topic *topic, float allocatedHoursForThisSession, bool isFinalChunk = true); // FIX 11: float
};

// ============================================================================
// 4. STRUCTS & CLASSES FOR LAYOUT (Doubly Linked List)
// ============================================================================
struct DailySession {
    tm scheduledDate;
    Topic **assignedTopics;
    float *allocatedHours;   // FIX 11: float
    int assignedTopicCount;
    int assignedTopicCapacity;
    float cumulativeHours;   // FIX 11: float

    StudySessionManager *sessionController;

    explicit DailySession(const tm &date, int sessionId, float dailyHourLimit, SessionType type = SessionType::Regular);
    ~DailySession();

    DailySession(const DailySession &) = delete;
    DailySession &operator=(const DailySession &) = delete;

    void assignTopic(Topic *topic, float allocatedHoursOverride = -1.0f, bool isFinalChunk = true); // FIX 11: float
    bool isFull(float dailyHourLimit) const { return cumulativeHours >= dailyHourLimit; } // FIX 11: float
    void render(int dayIndex) const;
    void serialize(ofstream &out) const;

private:
    void growIfNeeded();
};

struct DLLNode {
    DailySession *dailySession;
    DLLNode *previousNode;
    DLLNode *nextNode;

    explicit DLLNode(DailySession *session)
        : dailySession(session), previousNode(nullptr), nextNode(nullptr) {}
    ~DLLNode() { delete dailySession; }
};

class DoublyLinkedList {
public:
    DoublyLinkedList();
    ~DoublyLinkedList();

    DoublyLinkedList(const DoublyLinkedList &) = delete;
    DoublyLinkedList &operator=(const DoublyLinkedList &) = delete;

    void appendDailySession(DailySession *session);
    void insertAfterNode(DLLNode *targetNode, DailySession *session);
    void removeNode(DLLNode *targetNode);
    void truncateFromNode(DLLNode *targetNode);

    DLLNode *getFrontNode() const { return frontAnchor; }
    DLLNode *getRearNode() const { return rearAnchor; }
    int getTotalDays() const { return totalDayCount; }
    bool isEmpty() const { return totalDayCount == 0; }

    DLLNode *locateNodeFromDate(const tm &referenceDate) const;
    void display() const;
    void displayReverse() const;
    bool serialize(const string &filePath) const;
    bool deserialize(const string &filePath,
                     Topic * (*topicLookup)(int topicId, void *ctx),
                     void *lookupContext,
                     float dailyHourLimit,   // FIX 11: float
                     int sessionIdStart = 1);

private:
    DLLNode *frontAnchor;
    DLLNode *rearAnchor;
    int totalDayCount;
};

// ============================================================================
// 5. CLASS: Graph (From Scarch Data Structure)
// ============================================================================
struct Edge {
    int toId;
    int weight;
};

struct Node {
    int topicId;
    string name;
    vector<Edge> adjList;
    Node() : topicId(-1) {}
    Node(int id, string& nm) : topicId(id), name(nm) {}
};

class Graph {
private:
    vector<Node> nodes;
    int nodeCount;

    unordered_map<int, int> idToIndex;

    int indexOf(int topicId);
    bool dfsForCyclic(int index, vector<int>& colour);
    void dfsTrav(int index, vector<bool>& visited, vector<int>& result);

public:
    Graph() : nodeCount(0) {}

    void addNode(int id, string& name);
    void addEdge(int preId, int depId, int weight = 1);

    int size();
    const vector<Node>& getNodes();
    string getName(int id);
    void print();

    bool hasCycle();
    vector<int> topologicalSort();
    vector<int> BFS(int startID);
    vector<int> dfs(int startID);
};

// ============================================================================
// 6. CLASS: MinHeap
// ============================================================================
class MinHeap {
public:
    MinHeap(int capacity, int maxTopicId);
    ~MinHeap();

    MinHeap(const MinHeap&) = delete;
    MinHeap& operator=(const MinHeap&) = delete;

    void insert(Topic* topic);
    Topic* extractMin();
    Topic* peekMin() const;
    void decreaseKey(int topicId, float newPriority);
    void remove(int topicId);
    Topic* extractMinEligible(const std::function<bool(int topicId)>& isEligible);

    void refreshPriorities(const std::function<float(int topicId, float currentPriority)>& recompute);

    bool isEmpty() const { return size == 0; }
    int getSize() const { return size; }
    bool contains(int topicId) const;
    void print() const;

private:
    Topic** heap;
    int* posMap;
    int size;
    int capacity;
    int posMapSize;

    void heapifyUp(int idx);
    void heapifyDown(int idx);
    void swapNodes(int i, int j);
    void removeAt(int idx);

    int parent(int i) const { return (i - 1) / 2; }
    int leftChild(int i) const { return 2 * i + 1; }
    int rightChild(int i) const { return 2 * i + 2; }
};

// ============================================================================
// 7. CLASS: Subject
// ============================================================================
class Subject {
public:
    int id;
    string name;
    tm examDate;

    // OWNERSHIP INVARIANT: Subject is the sole owner of its Topic* array and
    // deletes each Topic in its destructor. Every other structure in this
    // codebase (Graph nodes, MinHeap, DailySession::assignedTopics,
    // StudySessionManager::topics) stores BORROWED raw Topic* pointers and
    // must never delete them. Do not add a `delete` for a Topic* anywhere
    // outside Subject::~Subject().
    Topic** topics;
    int topicCount;
    int topicCapacity;

    Subject(int id, const string& name, const tm& examDate);
    ~Subject();

    Subject(const Subject&) = delete;
    Subject& operator=(const Subject&) = delete;

    void addTopic(Topic* topic);
    Topic* findTopic(int topicId) const;
    int daysUntilExam(const tm& today) const;
    void print() const;
};

// ============================================================================
// 8. CLASS: Student
// ============================================================================
class Student {
public:
    int id;
    string name;
    float dailyHoursAvailable; // FIX 11: float so fractional hours (e.g. 6.5) are preserved
    Subject** subjects;
    int subjectCount;
    int subjectCapacity;

    Student(int id, const string& name, float hours); // FIX 11: float
    ~Student();

    Student(const Student&) = delete;
    Student& operator=(const Student&) = delete;

    void addSubject(Subject* s);
    Subject* findSubject(int subjectId) const;
    Topic* findTopic(int topicId) const;
    int countCompletedPrereqs(const Topic* t) const;

    // Persists every subject/topic this student owns (incl. each topic's
    // completed flag and prerequisite ids) so a plan can be fully restored
    // later — not just the session schedule. See loadFromFile().
    bool saveToFile(const string& filePath) const;

    // Clears all current subjects/topics on this Student and repopulates
    // them from a file written by saveToFile(). dailyHoursAvailable is
    // also restored. Returns false (leaving the student untouched) if the
    // file cannot be opened or is malformed.
    bool loadFromFile(const string& filePath);

    // Returns true only if every prerequisite of `t` is itself marked
    // completed. A prerequisite id that cannot be found in the roster at all
    // is treated as unsatisfied (returns false) — a dangling prereq id is a
    // data problem and must block completion rather than be silently ignored.
    bool allPrerequisitesCompleted(const Topic* t) const;

    int totalTopics() const;
    int maxTopicId() const;
    void print() const;
};

// ============================================================================
// 9. CLASS: PlannerEngine
// ============================================================================

// CompletionResult makes each outcome of markTopicDone explicit so the
// caller can display the right message for every case, including the
// prereq-blocked rejection that previously returned true silently.
enum class CompletionResult {
    Success,               // topic was incomplete and is now marked completed
    AlreadyCompleted,      // topic was already completed before this call — no-op
    BlockedByPrerequisite, // rejected: at least one prerequisite is not yet completed
    TopicNotFound          // rejected: no topic with this id exists
};

class PlannerEngine {
public:
    static constexpr int DEFAULT_DAYS_FALLBACK  = 14;

    explicit PlannerEngine(Student* student);
    ~PlannerEngine();

    PlannerEngine(const PlannerEngine&) = delete;
    PlannerEngine& operator=(const PlannerEngine&) = delete;

    void buildGraph();

    // FIX 10: buildPlan now throws std::runtime_error (with a clear message)
    // if any subject's exam date has already passed relative to `today`.
    // This prevents silently building a plan for an expired exam.
    void buildPlan(const tm& today);

    // Returns a CompletionResult so callers can distinguish a genuine new
    // completion (Success) from a harmless repeat (AlreadyCompleted) from an
    // actual rejection (BlockedByPrerequisite / TopicNotFound).
    // Only Success and AlreadyCompleted mean t->completed ends up true;
    // the two rejection cases leave all state completely untouched.
    //
    // FIX 4: topic-done propagation inside markTopicDone now only updates
    // sessions whose status is InProgress or Completed. Planned and Missed
    // sessions are skipped so completion is restricted to active sessions.
    CompletionResult markTopicDone(int topicId, const tm& today);

    // true for Success or AlreadyCompleted, false for the two rejection cases.
    static bool isAccepted(CompletionResult r) {
        return r == CompletionResult::Success || r == CompletionResult::AlreadyCompleted;
    }

    // Human-readable explanation for each CompletionResult.
    static string describeCompletionResult(CompletionResult r);

    // FIX 3: refreshPriorities is now called inside buildPlan (after loadHeap,
    // before packSessions) to guarantee heap ordering always reflects the
    // current completion state rather than stale values from a prior plan cycle.
    void refreshPriorities(const tm& asOf);

    void startSession(int sessionId, const tm& startTime);
    void completeSession(int sessionId, const tm& endTime, float actualHours, int focusScore);
    void addSessionNote(int sessionId, const tm& timestamp, const string& text);
    void auditMissedSessions(const tm& today);

    // Marks a single session as Missed (only takes effect if it's currently
    // Planned — mirrors StudySessionManager::markMissed's own guard).
    void markSessionMissed(int sessionId);

    // Steps a session's status back one stage (Completed->InProgress,
    // InProgress->Planned, Missed->Planned). Lets the user recover from an
    // accidental "Start" / "Complete" / "Mark Missed" click.
    void undoSessionStatus(int sessionId);

    // Reverses an accidental markTopicDone call: clears the topic's
    // completed flag and un-ticks it inside every session that references
    // it. Returns false if the topic doesn't exist or wasn't completed.
    bool undoTopicDone(int topicId, const tm& today);

    void displayPlan() const;
    void displayReverse() const;
    void displayGraph() { graph.print(); }
    void displaySessionDetail(int sessionId) const;
    void displayAllSummaries() const;
    void displayStats() const;

    bool saveToFile(const string& filePath) const;
    bool loadFromFile(const string& filePath);

    int getRemainingTopicCount() const;
    int getTotalDays() const { return plan.getTotalDays(); }
    const DoublyLinkedList& getPlan() const { return plan; }

    Student* studentRef() const { return student; }

private:
    Student* student;
    Graph graph;
    MinHeap* heap;
    DoublyLinkedList plan;
    int nextSessionId;
    tm planStart;

    unordered_map<int, StudySessionManager*> sessionCache;
    unordered_map<int, Subject*> subjectIndex;

    void buildSubjectIndex();
    void loadHeap(const vector<int>& topoOrder, const tm& asOf);
    void packSessions(tm startDate, std::set<int>& alreadyPlaced,
                      const std::unordered_map<int, float>& initialRemainingHours = {});
    void rebuildSessionCache();
    void resetHeap();
    // Walks the plan in chronological order and marks, for each topic, only
    // its LAST occurring session as "required for completion" — every earlier
    // session containing the same (split) topic is freed from blocking on it.
    // Re-run after anything that can rebuild/reload session structure
    // (buildPlan, loadFromFile) so the flags never go stale.
    void recomputeRequiredFlags();

    static tm advanceDay(const tm& date);
    Subject* subjectOf(int topicId) const;
    int daysForTopic(const Topic* t, const tm& asOf) const;

    StudySessionManager* findManager(int sessionId) const;
};

// ============================================================================
// 10. STRUCT & CLASS: PlannerStats
// ============================================================================
struct SubjectStats {
    int subjectId;
    string subjectName;
    float hoursStudied;
    int topicsCompleted;
    int topicsTotal;

    SubjectStats()
        : subjectId(0), hoursStudied(0.f), topicsCompleted(0), topicsTotal(0) {}
};

class PlannerStats {
public:
    PlannerStats(const DoublyLinkedList &plan, const Student *student);

    float averageFocusScore();
    float onTimeCompletionRate();
    int missedSessionStreak();
    int longestMissedStreak();

    vector<SubjectStats> &hoursPerSubject() { return subjectStats; }
    void print();

private:
    int totalSessions;
    int completedSessions;
    int missedSessions;
    float totalFocusScore;
    int currentStreak;
    int maxStreak;

    vector<SubjectStats> subjectStats;

    int subjectIndexFor(int subjectId) const;
    static string bar(float ratio, int width = 20);
};