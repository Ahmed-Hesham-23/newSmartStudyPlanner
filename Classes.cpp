#include <iostream>
#include <cstring>
#include <stdexcept>
#include <ctime>
#include <string>
#include <vector>
#include <queue>
#include <algorithm>
#include <iomanip>
#include <fstream>
#include <sstream>
#include "Classes.h"
using namespace std;

// ============================================================================
// 1. IMPLEMENTATION: Topic
// ============================================================================

void Topic::copyFrom(const Topic& o) {
    id = o.id;
    name = o.name;
    difficulty = o.difficulty;
    priority = o.priority;
    estimatedHours = o.estimatedHours;
    completed = o.completed;
    subjectId = o.subjectId;
    prereqCount = o.prereqCount;
    prereqCapacity = o.prereqCapacity;
    if (o.prereqCapacity > 0) {
        prereqIds = new int[o.prereqCapacity];
        memcpy(prereqIds, o.prereqIds, o.prereqCount * sizeof(int));
    } else {
        prereqIds = nullptr;
    }
}

void Topic::freeArr() {
    delete[] prereqIds;
    prereqIds = nullptr;
    prereqCount = 0;
    prereqCapacity = 0;
}


Topic::Topic(int id, const string& name,
             int difficulty, float estimatedHours, int subjectId)
    : id(id), name(name),
      difficulty(max(1, min(5, difficulty))),
      priority(0.0f),
      estimatedHours(max(0.5f, min(20.0f, estimatedHours))),
      completed(false),
      subjectId(subjectId),
      prereqIds(nullptr), prereqCount(0), prereqCapacity(0) {}

Topic::Topic(const Topic& o) {
    copyFrom(o);
}

Topic& Topic::operator=(const Topic& o) {
    if (this != &o) {
        freeArr();
        copyFrom(o);
    }
    return *this;
}

Topic::~Topic() {
    freeArr();
}

float Topic::calculatePriority(int daysUntilExam, int completedPrereqs) const {
    const float w1 = 3.0f;
    const float w2 = 1.5f;
    float urgency = (static_cast<float>(difficulty) * w1) / static_cast<float>(daysUntilExam + 1);
    float prereqRatio = (prereqCount > 0)
                            ? static_cast<float>(completedPrereqs) / prereqCount
                            : 1.0f;
    float bonus = prereqRatio * w2;

    return urgency - bonus;
}


void Topic::addPrerequisite(int prereqId) {
    if (prereqId == id) {
        cerr << "  [!] Topic " << id
             << ": a topic cannot be its own prerequisite. Ignored.\n";
        return;
    }

    for (int i = 0; i < prereqCount; ++i) {
        if (prereqIds[i] == prereqId) {
            cerr << "  [!] Topic " << id
                 << ": prerequisite " << prereqId
                 << " already registered. Ignored.\n";
            return;
        }
    }

    if (prereqCount == prereqCapacity) {
        int newCap = (prereqCapacity == 0) ? 4 : prereqCapacity * 2;
        int* newArr = new int[newCap];
        for (int i = 0; i < prereqCount; ++i) newArr[i] = prereqIds[i];
        delete[] prereqIds;
        prereqIds = newArr;
        prereqCapacity = newCap;
    }

    prereqIds[prereqCount++] = prereqId;
}

void Topic::print() const {
    cout << "  Topic[" << id << "] \"" << name << "\""
         << " | Diff: " << difficulty
         << " | Hrs: "  << estimatedHours
         << " | Prio: " << priority
         << " | Done: " << (completed ? "Yes" : "No") << "\n";
}

// ============================================================================
// 2. IMPLEMENTATION: StudySessionManager
// ============================================================================

StudySessionManager::StudySessionManager(int sessionId, const tm& date,
                                         float plannedHours, SessionType type)
    : sessionId(sessionId),
      date(date),
      status(SessionStatus::Planned),
      type(type),
      plannedHours(plannedHours),
      actualHours(0.0f),
      startRecorded(false),
      endRecorded(false),
      focusScore(0),
      topics(nullptr),
      topicDone(nullptr),
      topicDoneTime(nullptr),
      allocatedHours(nullptr),
      requiredForCompletion(nullptr),
      topicCount(0),
      topicCapacity(0),
      notes(nullptr),
      noteCount(0),
      noteCapacity(0),
      plannedBreaks(0),
      minutesPerBreak(0),
      actualBreakMinutes(0) {
    std::memset(&startTime, 0, sizeof(startTime));
    std::memset(&endTime,   0, sizeof(endTime));
}

StudySessionManager::~StudySessionManager() {
    delete[] topics;
    delete[] topicDone;
    delete[] topicDoneTime;
    delete[] allocatedHours;
    delete[] requiredForCompletion;
    delete[] notes;
}

void StudySessionManager::registerTopic(Topic *topic) {
    registerTopic(topic, topic ? topic->estimatedHours : 0.0f);
}

void StudySessionManager::registerTopic(Topic *topic, float allocatedHoursForThisSession, bool isFinalChunk) {
    if (!topic) return;
    if (topicCount == topicCapacity) {
        growTopics();
    }
    topics[topicCount] = topic;
    topicDone[topicCount] = topic->completed;
    allocatedHours[topicCount] = allocatedHoursForThisSession;
    requiredForCompletion[topicCount] = isFinalChunk;
    std::memset(&topicDoneTime[topicCount], 0, sizeof(std::tm));
    topicCount++;
}


bool StudySessionManager::markTopicDone(int topicId, const std::tm &completionTime) {
    int idx = indexOfTopic(topicId);
    if (idx == -1) return false;

    topicDone[idx] = true;
    topicDoneTime[idx] = completionTime;

    if (status == SessionStatus::InProgress && allTopicsDone()) {
        status = SessionStatus::Completed;
    }
    return true;
}

void StudySessionManager::startSession(const std::tm &startTime) {
    if (status == SessionStatus::Missed) {
        throw std::runtime_error("Cannot start a session that has been marked as Missed.");
    }
    this->startTime = startTime;
    this->startRecorded = true;
    this->status = SessionStatus::InProgress;
}

void StudySessionManager::completeSession(const std::tm &endTime, float actualHours, int focusScore) {
    if (status != SessionStatus::InProgress) {
        throw std::runtime_error("Cannot complete a session that is not In Progress.");
    }
    if (focusScore < 0 || focusScore > 100) {
        throw std::out_of_range("Focus score must be between 0 and 100.");
    }

    if (!allTopicsDone()) {
        int remaining = 0;
        for (int i = 0; i < topicCount; ++i) {
            if (requiredForCompletion[i] && !topicDone[i]) remaining++;
        }
        throw std::runtime_error(
            "Cannot complete session: " + std::to_string(remaining) +
            " topic(s) have not been marked done yet. "
            "Use option 7 to mark each topic done before completing the session.");
    }

    this->endTime = endTime;
    this->endRecorded = true;
    this->actualHours = actualHours;
    this->focusScore = focusScore;
    this->status = SessionStatus::Completed;
}

void StudySessionManager::markMissed() {
    if (status == SessionStatus::Planned) {
        status = SessionStatus::Missed;
    }
}

void StudySessionManager::undoTopic(int topicId) {
    int idx = indexOfTopic(topicId);
    if (idx == -1) return;
    if (!topicDone[idx]) return;

    topicDone[idx] = false;
    std::memset(&topicDoneTime[idx], 0, sizeof(std::tm));

    // If marking this topic done was what completed the session, drop the
    // session back to InProgress so it accurately reflects unfinished work.
    if (status == SessionStatus::Completed) {
        status = SessionStatus::InProgress;
        endRecorded = false;
    }
}

void StudySessionManager::revertStatus() {
    if (status == SessionStatus::Missed) {
        status = SessionStatus::Planned;
    } else if (status == SessionStatus::Completed) {
        status = SessionStatus::InProgress;
        endRecorded = false;
    } else if (status == SessionStatus::InProgress) {
        status = SessionStatus::Planned;
        startRecorded = false;
    }
}

void StudySessionManager::restoreState(SessionStatus st, float actualHrs, int focus) {
    status      = st;
    actualHours = actualHrs;
    focusScore  = focus;
}

void StudySessionManager::addNote(const std::tm &timestamp, const std::string &text) {
    if (noteCount == noteCapacity) {
        growNotes();
    }
    notes[noteCount++] = new SessionNote(timestamp, text);
}

void StudySessionManager::setPlannedBreaks(int breakCount, int minutesPerBreak) {
    this->plannedBreaks = breakCount;
    this->minutesPerBreak = minutesPerBreak;
}

void StudySessionManager::recordActualBreak(int durationMinutes) {
    this->actualBreakMinutes += durationMinutes;
}

int StudySessionManager::getCompletedCount() const {
    int count = 0;
    for (int i = 0; i < topicCount; ++i) {
        if (topicDone[i]) count++;
    }
    return count;
}

float StudySessionManager::getAllocatedHours(int topicId) const {
    int idx = indexOfTopic(topicId);
    if (idx == -1) return 0.0f;
    return allocatedHours[idx];
}

bool StudySessionManager::hasTopic(int topicId) const {
    return indexOfTopic(topicId) != -1;
}

void StudySessionManager::setRequiredForCompletion(int topicId, bool required) {
    int idx = indexOfTopic(topicId);
    if (idx == -1) return;
    requiredForCompletion[idx] = required;
}

float StudySessionManager::completionRatio() const {
    if (topicCount == 0) return 1.0f;
    return static_cast<float>(getCompletedCount()) / topicCount;
}

bool StudySessionManager::allTopicsDone() const {
    for (int i = 0; i < topicCount; ++i) {
        if (requiredForCompletion[i] && !topicDone[i]) return false;
    }
    return true;
}

bool StudySessionManager::isMissed(const std::tm &today) const {
    std::tm mutableDate = date;
    std::tm mutableToday = today;
    std::time_t sessionTime = std::mktime(&mutableDate);
    std::time_t todayTime = std::mktime(&mutableToday);
    return (sessionTime < todayTime) && (status == SessionStatus::Planned);
}

float StudySessionManager::efficiencyRatio() const {
    if (actualHours <= 0.0f) return 0.0f;
    return static_cast<float>(plannedHours) / actualHours;
}

void StudySessionManager::printSummary() const {
    std::cout << "Session ID: " << sessionId << " | Date: ";
    printTime(date);
    std::cout << " | Status: " << statusToString(status)
              << " | Type: " << typeToString(type)
              << " | Topics: " << getCompletedCount() << "/" << topicCount << "\n";
}

void StudySessionManager::printDetailed() const {
    std::cout << "========================================\n";
    std::cout << "STUDY SESSION PROFILE (ID: " << sessionId << ")\n";
    std::cout << "========================================\n";
    std::cout << "Date           : "; printTime(date); std::cout << "\n";
    std::cout << "Status         : " << statusToString(status) << "\n";
    std::cout << "Type           : " << typeToString(type) << "\n";
    std::cout << "Hours (Plan)   : " << plannedHours << " hrs\n";
    if (endRecorded) {
        std::cout << "Hours (Actual) : " << actualHours << " hrs\n";
        std::cout << "Focus Score    : " << focusScore << "/100\n";
        std::cout << "Efficiency     : " << efficiencyRatio() << "\n";
    }
    std::cout << "Breaks (Plan)  : " << plannedBreaks << " breaks (" << minutesPerBreak << " mins each)\n";
    std::cout << "Breaks (Actual): " << actualBreakMinutes << " mins total\n";

    std::cout << "\nAssigned Topics:\n";
    for (int i = 0; i < topicCount; ++i) {
        std::cout << "  - [" << (topicDone[i] ? "X" : " ") << "] ID: " << topics[i]->id
                  << " | " << topics[i]->name
                  << " | Allocated: " << allocatedHours[i] << " hrs";
        if (topicDone[i] && topicDoneTime[i].tm_year != 0) {
            std::cout << " (Done at: "; printTime(topicDoneTime[i]); std::cout << ")";
        }
        std::cout << "\n";
    }

    if (noteCount > 0) {
        std::cout << "\nSession Notes:\n";
        for (int i = 0; i < noteCount; ++i) {
            std::cout << "  ["; printTime(notes[i]->timestamp); std::cout << "] " << notes[i]->text << "\n";
        }
    }
    std::cout << "========================================\n";
}

void StudySessionManager::growTopics() {
    int newCap = (topicCapacity == 0) ? 4 : topicCapacity * 2;
    Topic  **tArr  = new Topic*[newCap];
    bool   *dArr   = new bool[newCap];
    std::tm *dtArr = new std::tm[newCap];
    float  *ahArr  = new float[newCap];
    bool   *rfcArr = new bool[newCap];

    for (int i = 0; i < topicCount; ++i) {
        tArr[i]  = topics[i];
        dArr[i]  = topicDone[i];
        dtArr[i] = topicDoneTime[i];
        ahArr[i] = allocatedHours[i];
        rfcArr[i] = requiredForCompletion[i];
    }

    delete[] topics;
    delete[] topicDone;
    delete[] topicDoneTime;
    delete[] allocatedHours;
    delete[] requiredForCompletion;
    topics         = tArr;
    topicDone      = dArr;
    topicDoneTime  = dtArr;
    allocatedHours = ahArr;
    requiredForCompletion = rfcArr;
    topicCapacity  = newCap;
}

void StudySessionManager::growNotes() {
    if (noteCount < noteCapacity) return;
    int           newCap = (noteCapacity == 0) ? 4 : noteCapacity * 2;
    SessionNote** arr    = new SessionNote*[newCap];
    for (int i = 0; i < noteCount; ++i) arr[i] = notes[i];
    delete[] notes;
    notes        = arr;
    noteCapacity = newCap;
}

int StudySessionManager::indexOfTopic(int topicId) const {
    for (int i = 0; i < topicCount; ++i)
        if (topics[i]->id == topicId) return i;
    return -1;
}

std::string StudySessionManager::statusToString(SessionStatus s) {
    switch (s) {
        case SessionStatus::Planned:    return "Planned";
        case SessionStatus::InProgress: return "In Progress";
        case SessionStatus::Completed:  return "Completed";
        case SessionStatus::Missed:     return "Missed";
    }
    return "Unknown";
}

std::string StudySessionManager::typeToString(SessionType t) {
    switch (t) {
        case SessionType::Regular:  return "Regular";
        case SessionType::Revision: return "Revision";
        case SessionType::Exam:     return "Exam";
    }
    return "Unknown";
}

void StudySessionManager::printTime(const std::tm &t) {
    int year  = t.tm_year + 1900;
    int month = t.tm_mon  + 1;
    int day   = t.tm_mday;

    std::cout << year << "-";
    if (month < 10) std::cout << "0";
    std::cout << month << "-";
    if (day   < 10) std::cout << "0";
    std::cout << day;
}

// ============================================================================
// 3. IMPLEMENTATION: Subject
// ============================================================================

Subject::Subject(int id, const std::string& name, const std::tm& examDate)
    : id(id), name(name), examDate(examDate),
      topics(nullptr), topicCount(0), topicCapacity(0) {}

Subject::~Subject() {
    for (int i = 0; i < topicCount; ++i) delete topics[i];
    delete[] topics;
}

void Subject::addTopic(Topic* topic) {
    if (topicCount == topicCapacity) {
        int newCap = (topicCapacity == 0) ? 4 : topicCapacity * 2;
        Topic** arr = new Topic*[newCap];
        for (int i = 0; i < topicCount; ++i) arr[i] = topics[i];
        delete[] topics;
        topics = arr;
        topicCapacity = newCap;
    }
    topics[topicCount++] = topic;
}

Topic* Subject::findTopic(int topicId) const {
    for (int i = 0; i < topicCount; ++i)
        if (topics[i]->id == topicId) return topics[i];
    return nullptr;
}

int Subject::daysUntilExam(const tm& today) const {
    tm ec = examDate;
    tm tc = today;
    double d = difftime(mktime(&ec), mktime(&tc));
    return static_cast<int>(d / (24 * 3600));
}

void Subject::print() const {
    tm temp = examDate;
    cout << "Subject[" << id << "] \"" << name << "\" | Exam Date: ";
    StudySessionManager::printTime(temp);
    cout << " | Total Topics: " << topicCount << "\n";
    for (int i = 0; i < topicCount; ++i) {
        cout << "  ";
        topics[i]->print();
    }
}

// ============================================================================
// 4. IMPLEMENTATION: Student
// ============================================================================

Student::Student(int id, const string& name, float dailyHours)
    : id(id), name(name), dailyHoursAvailable(dailyHours),
      subjects(nullptr), subjectCount(0), subjectCapacity(0) {}

Student::~Student() {
    for (int i = 0; i < subjectCount; ++i) delete subjects[i];
    delete[] subjects;
}

void Student::addSubject(Subject* s) {
    if (!s) return;
    if (subjectCount == subjectCapacity) {
        int newCap = (subjectCapacity == 0) ? 4 : subjectCapacity * 2;
        Subject** arr = new Subject*[newCap];
        for (int i = 0; i < subjectCount; ++i) arr[i] = subjects[i];
        delete[] subjects;
        subjects = arr;
        subjectCapacity = newCap;
    }
    subjects[subjectCount++] = s;
}

Subject* Student::findSubject(int subjectId) const {
    for (int i = 0; i < subjectCount; ++i)
        if (subjects[i]->id == subjectId) return subjects[i];
    return nullptr;
}

bool Student::saveToFile(const string& filePath) const {
    ofstream out(filePath);
    if (!out.is_open()) return false;

    out << dailyHoursAvailable << "\n";
    out << subjectCount << "\n";

    for (int si = 0; si < subjectCount; ++si) {
        Subject* sub = subjects[si];
        tm examCopy = sub->examDate;
        time_t examEpoch = mktime(&examCopy);

        out << sub->id << "\n";
        out << sub->name << "\n";
        out << static_cast<long long>(examEpoch) << "\n";
        out << sub->topicCount << "\n";

        for (int ti = 0; ti < sub->topicCount; ++ti) {
            Topic* t = sub->topics[ti];
            out << t->id << "\n";
            out << t->name << "\n";
            out << t->difficulty << "\n";
            out << t->estimatedHours << "\n";
            out << (t->completed ? 1 : 0) << "\n";
            out << t->prereqCount << "\n";
            for (int pi = 0; pi < t->prereqCount; ++pi)
                out << t->prereqIds[pi] << (pi + 1 < t->prereqCount ? " " : "");
            out << "\n";
        }
    }
    return true;
}

bool Student::loadFromFile(const string& filePath) {
    ifstream in(filePath);
    if (!in.is_open()) return false;

    auto readLine = [&]() -> string {
        string l;
        std::getline(in, l);
        while (!l.empty() && (l.back() == '\r' || l.back() == '\n')) l.pop_back();
        return l;
    };

    float newDailyHours;
    int   newSubjectCount;
    try {
        newDailyHours   = stof(readLine());
        newSubjectCount = stoi(readLine());
    } catch (...) {
        return false;
    }

    // Build the new roster in a temporary array first so a malformed file
    // can never leave the student in a half-replaced state.
    vector<Subject*> freshSubjects;
    freshSubjects.reserve(newSubjectCount);

    try {
        for (int si = 0; si < newSubjectCount; ++si) {
            int sid       = stoi(readLine());
            string sname  = readLine();
            long long ee  = stoll(readLine());
            int topicCnt  = stoi(readLine());

            time_t et = static_cast<time_t>(ee);
            tm examTm{};
            tm* tmp = localtime(&et);
            if (tmp) examTm = *tmp;

            Subject* sub = new Subject(sid, sname, examTm);

            for (int ti = 0; ti < topicCnt; ++ti) {
                int tid      = stoi(readLine());
                string tname = readLine();
                int diff     = stoi(readLine());
                float est    = stof(readLine());
                int comp     = stoi(readLine());
                int preCount = stoi(readLine());
                string preLine = readLine();

                Topic* topic = new Topic(tid, tname, diff, est, sid);
                topic->completed = (comp != 0);

                if (preCount > 0 && !preLine.empty()) {
                    std::istringstream iss(preLine);
                    int pid;
                    while (iss >> pid) topic->addPrerequisite(pid);
                }
                sub->addTopic(topic);
            }
            freshSubjects.push_back(sub);
        }
    } catch (...) {
        for (Subject* s : freshSubjects) delete s;
        return false;
    }

    // Replace the old roster only once everything parsed successfully.
    for (int i = 0; i < subjectCount; ++i) delete subjects[i];
    delete[] subjects;
    subjects        = nullptr;
    subjectCount    = 0;
    subjectCapacity = 0;

    dailyHoursAvailable = newDailyHours;
    for (Subject* s : freshSubjects) addSubject(s);

    return true;
}

Topic* Student::findTopic(int topicId) const {
    for (int i = 0; i < subjectCount; i++) {
        Topic* t = subjects[i]->findTopic(topicId);
        if (t) return t;
    }
    return nullptr;
}

int Student::countCompletedPrereqs(const Topic* t) const {
    int count = 0;
    for (int i = 0; i < t->prereqCount; ++i) {
        Topic* p = findTopic(t->prereqIds[i]);
        if (p && p->completed) ++count;
    }
    return count;
}

bool Student::allPrerequisitesCompleted(const Topic* t) const {
    if (!t) return false;
    for (int i = 0; i < t->prereqCount; ++i) {
        Topic* p = findTopic(t->prereqIds[i]);
        if (!p || !p->completed) return false;
    }
    return true;
}

int Student::maxTopicId() const {
    int mx = 0;
    for (int i = 0; i < subjectCount; ++i)
        for (int j = 0; j < subjects[i]->topicCount; ++j)
            if (subjects[i]->topics[j]->id > mx)
                mx = subjects[i]->topics[j]->id;
    return mx;
}

int Student::totalTopics() const {
    int total = 0;
    for (int i = 0; i < subjectCount; ++i)
        total += subjects[i]->topicCount;
    return total;
}

void Student::print() const {
    cout << "Student ID: " << id
         << " | Name: " << name
         << " | Hours available daily: " << dailyHoursAvailable << "\n";
    cout << "Enrolled in " << subjectCount << " subjects:\n";
    for (int i = 0; i < subjectCount; ++i)
        subjects[i]->print();
}

// ============================================================================
// 5. IMPLEMENTATION: MinHeap
// ============================================================================

MinHeap::MinHeap(int capacity, int maxTopicId)
    : size(0), capacity(capacity), posMapSize(maxTopicId + 1) {
    heap   = new Topic*[capacity];
    posMap = new int[posMapSize];
    std::memset(posMap, -1, posMapSize * sizeof(int));
}

MinHeap::~MinHeap() {
    delete[] heap;
    delete[] posMap;
}

bool MinHeap::contains(int topicId) const {
    if (topicId < 0 || topicId >= posMapSize) return false;
    return posMap[topicId] != -1;
}

void MinHeap::insert(Topic* topic) {
    if (size >= capacity)
        throw std::overflow_error("MinHeap::insert — capacity exceeded.");
    if (topic->id < 0 || topic->id >= posMapSize)
        throw std::out_of_range("MinHeap::insert — topic id out of posMap range.");

    heap[size]        = topic;
    posMap[topic->id] = size;
    ++size;
    heapifyUp(size - 1);
}

Topic* MinHeap::extractMin() {
    if (size == 0) return nullptr;

    Topic* minTopic = heap[0];
    posMap[minTopic->id] = -1;

    if (size > 1) {
        heap[0] = heap[size - 1];
        posMap[heap[0]->id] = 0;
        --size;
        heapifyDown(0);
    } else {
        --size;
    }

    return minTopic;
}

Topic* MinHeap::peekMin() const {
    if (size == 0) return nullptr;
    return heap[0];
}

void MinHeap::decreaseKey(int topicId, float newPriority) {
    if (topicId < 0 || topicId >= posMapSize) return;
    int idx = posMap[topicId];
    if (idx == -1) return;

    if (newPriority > heap[idx]->priority) return;

    heap[idx]->priority = newPriority;
    heapifyUp(idx);
}

void MinHeap::removeAt(int idx) {
    if (idx < 0 || idx >= size) return;

    posMap[heap[idx]->id] = -1;
    int lastIdx = size - 1;

    if (idx == lastIdx) {
        --size;
        return;
    }

    heap[idx] = heap[lastIdx];
    posMap[heap[idx]->id] = idx;
    --size;

    int parentIdx = parent(idx);
    if (idx > 0 && heap[parentIdx]->priority > heap[idx]->priority) {
        heapifyUp(idx);
    } else {
        heapifyDown(idx);
    }
}

void MinHeap::remove(int topicId) {
    if (topicId < 0 || topicId >= posMapSize) return;
    int idx = posMap[topicId];
    if (idx == -1) return;
    removeAt(idx);
}

Topic* MinHeap::extractMinEligible(const std::function<bool(int topicId)>& isEligible) {
    std::vector<Topic*> skipped;
    Topic* found = nullptr;

    while (!isEmpty()) {
        Topic* candidate = peekMin();
        if (!candidate) break;

        if (isEligible(candidate->id)) {
            found = extractMin();
            break;
        }

        skipped.push_back(extractMin());
    }

    for (Topic* s : skipped) insert(s);

    return found;
}

void MinHeap::refreshPriorities(const std::function<float(int topicId, float currentPriority)>& recompute) {
    for (int i = 0; i < size; ++i) {
        heap[i]->priority = recompute(heap[i]->id, heap[i]->priority);
    }
    for (int i = (size / 2) - 1; i >= 0; --i) {
        heapifyDown(i);
    }
}

void MinHeap::heapifyUp(int idx) {
    while (idx > 0) {
        int p = parent(idx);
        if (heap[p]->priority > heap[idx]->priority) {
            swapNodes(p, idx);
            idx = p;
        } else {
            break;
        }
    }
}

void MinHeap::heapifyDown(int idx) {
    while (true) {
        int smallest = idx;
        int lc = leftChild(idx);
        int rc = rightChild(idx);

        if (lc < size && heap[lc]->priority < heap[smallest]->priority)
            smallest = lc;
        if (rc < size && heap[rc]->priority < heap[smallest]->priority)
            smallest = rc;

        if (smallest != idx) {
            swapNodes(idx, smallest);
            idx = smallest;
        } else {
            break;
        }
    }
}

void MinHeap::swapNodes(int i, int j) {
    Topic* tmp = heap[i];
    heap[i]    = heap[j];
    heap[j]    = tmp;

    posMap[heap[i]->id] = i;
    posMap[heap[j]->id] = j;
}

void MinHeap::print() const {
    std::cout << "=== MinHeap Snapshot (Size: " << size << ") ===\n";
    for (int i = 0; i < size; ++i) {
        std::cout << "  Heap[" << i << "] -> Topic ID: " << heap[i]->id
                  << ", Priority: " << heap[i]->priority
                  << ", Name: \"" << heap[i]->name << "\"\n";
    }
    std::cout << "=======================================\n";
}

// ============================================================================
// 6. IMPLEMENTATION: Graph
// ============================================================================

int Graph::indexOf(int topicId) {
    auto it = idToIndex.find(topicId);
    return (it != idToIndex.end()) ? it->second : -1;
}

bool Graph::dfsForCyclic(int index, vector<int>& colour) {
    colour[index] = 1;
    for (auto& e : nodes[index].adjList) {
        int nIndex = indexOf(e.toId);
        if (nIndex == -1) continue;
        if (colour[nIndex] == 1) return true;
        if (colour[nIndex] == 0 && dfsForCyclic(nIndex, colour)) return true;
    }
    colour[index] = 2;
    return false;
}

void Graph::dfsTrav(int index, vector<bool>& visited, vector<int>& result) {
    visited[index] = true;
    result.push_back(nodes[index].topicId);
    for (auto& e : nodes[index].adjList) {
        int nIndex = indexOf(e.toId);
        if (nIndex != -1 && !visited[nIndex])
            dfsTrav(nIndex, visited, result);
    }
}

void Graph::addNode(int id, string& name) {
    if (indexOf(id) != -1) {
        throw invalid_argument("Topic with this standard identifier already registered.");
    }
    nodes.push_back(Node(id, name));
    idToIndex[id] = (int)nodes.size() - 1;
    nodeCount = (int)nodes.size();
}

void Graph::addEdge(int preId, int depId, int weight) {
    int srcIdx  = indexOf(preId);
    int destIdx = indexOf(depId);
    if (srcIdx == -1 || destIdx == -1) {
        throw invalid_argument("Prerequisite link endpoints missing from topology map.");
    }
    Edge e;
    e.toId   = depId;
    e.weight = weight;
    nodes[srcIdx].adjList.push_back(e);
}

int Graph::size() { return nodeCount; }

const vector<Node>& Graph::getNodes() { return nodes; }

string Graph::getName(int id) {
    int idx = indexOf(id);
    return (idx != -1) ? nodes[idx].name : "Missing Topic Node References";
}

void Graph::print() {
    cout << "\n------ Graph Dependencies Representation Snapshot ------\n";
    for (const auto& node : nodes) {
        cout << "Topic Node [" << node.topicId << "] : " << node.name;
        if (!node.adjList.empty()) {
            cout << " -> Unlocks paths into: ";
            for (const auto& edge : node.adjList) {
                cout << "Topic Node [" << edge.toId
                     << "] (Weight / Hours Required: " << edge.weight << " hrs) ";
            }
        }
        cout << "\n";
    }
}

bool Graph::hasCycle() {
    vector<int> colour(nodes.size(), 0);
    for (int i = 0; i < (int)nodes.size(); i++) {
        if (colour[i] == 0) {
            if (dfsForCyclic(i, colour)) return true;
        }
    }
    return false;
}

vector<int> Graph::topologicalSort() {
    int n = (int)nodes.size();
    vector<int> inDegree(n, 0);
    for (const auto& node : nodes) {
        for (const auto& edge : node.adjList) {
            int downstreamIdx = indexOf(edge.toId);
            if (downstreamIdx != -1) inDegree[downstreamIdx]++;
        }
    }
    queue<int> q;
    for (int i = 0; i < n; i++) {
        if (inDegree[i] == 0) q.push(i);
    }
    vector<int> order;
    while (!q.empty()) {
        int current = q.front();
        q.pop();
        order.push_back(nodes[current].topicId);
        for (auto& e : nodes[current].adjList) {
            int nIndex = indexOf(e.toId);
            if (nIndex == -1) continue;
            if (--inDegree[nIndex] == 0) q.push(nIndex);
        }
    }
    if ((int)order.size() != n)
        throw std::runtime_error(
            "Graph::topologicalSort — cycle detected in dependency graph!");
    return order;
}

vector<int> Graph::BFS(int startID) {
    int sIndex = indexOf(startID);
    if (sIndex == -1) {
        cout << "Invalid Id\n";
        return {};
    }
    vector<bool> visited(nodes.size(), false);
    vector<int> result;
    queue<int> q;
    q.push(sIndex);
    visited[sIndex] = true;

    while (!q.empty()) {
        int cur = q.front();
        q.pop();
        result.push_back(nodes[cur].topicId);
        for (const auto& nb : nodes[cur].adjList) {
            int nIdx = indexOf(nb.toId);
            if (nIdx != -1 && !visited[nIdx]) {
                visited[nIdx] = true;
                q.push(nIdx);
            }
        }
    }
    return result;
}

vector<int> Graph::dfs(int startID) {
    int sIndex = indexOf(startID);
    if (sIndex == -1) {
        cout << "Invalid Reference Id\n";
        return {};
    }
    vector<bool> visited(nodes.size(), false);
    vector<int> result;
    dfsTrav(sIndex, visited, result);
    return result;
}

// ============================================================================
// 7. IMPLEMENTATION: DoublyLinkedList
// ============================================================================

DailySession::DailySession(const tm &date, int sessionId, float dailyHourLimit, SessionType type)
    : scheduledDate(date),
      assignedTopics(nullptr),
      allocatedHours(nullptr),
      assignedTopicCount(0),
      assignedTopicCapacity(0),
      cumulativeHours(0.0f) {
    sessionController = new StudySessionManager(sessionId, date, dailyHourLimit, type);
}

DailySession::~DailySession() {
    delete[] assignedTopics;
    delete[] allocatedHours;
    delete sessionController;
}

void DailySession::growIfNeeded() {
    if (assignedTopicCount != assignedTopicCapacity) return;
    int newCapacity = (assignedTopicCapacity == 0) ? 4 : assignedTopicCapacity * 2;

    Topic **expandedTopics = new Topic*[newCapacity];
    float  *expandedHours  = new float[newCapacity];

    for (int i = 0; i < assignedTopicCount; ++i) {
        expandedTopics[i] = assignedTopics[i];
        expandedHours[i]  = allocatedHours[i];
    }
    delete[] assignedTopics;
    delete[] allocatedHours;
    assignedTopics        = expandedTopics;
    allocatedHours        = expandedHours;
    assignedTopicCapacity = newCapacity;
}

void DailySession::assignTopic(Topic *topic, float allocatedHoursOverride, bool isFinalChunk) {
    if (!topic) return;

    float hoursForThisDay = (allocatedHoursOverride >= 0.0f)
                            ? allocatedHoursOverride
                            : topic->estimatedHours;

    growIfNeeded();

    assignedTopics[assignedTopicCount] = topic;
    allocatedHours[assignedTopicCount] = hoursForThisDay;
    assignedTopicCount++;
    cumulativeHours += hoursForThisDay;
    sessionController->registerTopic(topic, hoursForThisDay, isFinalChunk);
}

void DailySession::render(int dayIndex) const {
    cout << " [Day " << dayIndex << "] Date: ";
    StudySessionManager::printTime(scheduledDate);
    cout << " | Allocated Load: " << cumulativeHours << " hrs";

    SessionStatus currentStatus = sessionController->getStatus();
    if (currentStatus != SessionStatus::Planned) {
        cout << " [Execution Mode: "
             << (currentStatus == SessionStatus::Completed  ? "COMPLETED"  :
                 currentStatus == SessionStatus::InProgress ? "IN-PROGRESS" : "MISSED")
             << "]";
    }
    cout << "\n";

    for (int idx = 0; idx < assignedTopicCount; ++idx) {
        cout << "    -> Topic ID (" << assignedTopics[idx]->id << "): "
             << assignedTopics[idx]->name
             << " (" << allocatedHours[idx] << " hrs)";
        if (allocatedHours[idx] < assignedTopics[idx]->estimatedHours) {
            cout << " [partial of " << assignedTopics[idx]->estimatedHours << " hrs total]";
        }
        cout << "\n";
    }
}

void DailySession::serialize(ofstream &out) const {
    tm tmpDate = scheduledDate;
    time_t epochTime = mktime(&tmpDate);

    SessionStatus st = sessionController ? sessionController->getStatus()      : SessionStatus::Planned;
    float aHours      = sessionController ? sessionController->getActualHours() : 0.0f;
    int   fScore       = sessionController ? sessionController->getFocusScore() : 0;

    out << static_cast<long long>(epochTime) << " "
        << cumulativeHours << " "
        << assignedTopicCount << " "
        << static_cast<int>(st) << " "
        << aHours << " "
        << fScore << "\n";

    for (int i = 0; i < assignedTopicCount; ++i)
        out << assignedTopics[i]->id << (i == assignedTopicCount - 1 ? "" : " ");
    out << "\n";

    for (int i = 0; i < assignedTopicCount; ++i)
        out << allocatedHours[i] << (i == assignedTopicCount - 1 ? "" : " ");
    out << "\n";
}

DoublyLinkedList::DoublyLinkedList()
    : frontAnchor(nullptr), rearAnchor(nullptr), totalDayCount(0) {}

DoublyLinkedList::~DoublyLinkedList() {
    DLLNode *current = frontAnchor;
    while (current) {
        DLLNode *successor = current->nextNode;
        delete current;
        current = successor;
    }
}

void DoublyLinkedList::appendDailySession(DailySession *session) {
    if (!session) return;
    auto *newNode = new DLLNode(session);

    if (!frontAnchor) {
        frontAnchor = newNode;
        rearAnchor  = newNode;
    } else {
        rearAnchor->nextNode   = newNode;
        newNode->previousNode  = rearAnchor;
        rearAnchor             = newNode;
    }
    totalDayCount++;
}

void DoublyLinkedList::insertAfterNode(DLLNode *targetNode, DailySession *session) {
    if (!targetNode || !session) return;
    auto *newNode = new DLLNode(session);

    newNode->nextNode     = targetNode->nextNode;
    newNode->previousNode = targetNode;

    if (targetNode->nextNode) {
        targetNode->nextNode->previousNode = newNode;
    } else {
        rearAnchor = newNode;
    }
    targetNode->nextNode = newNode;
    totalDayCount++;
}

void DoublyLinkedList::removeNode(DLLNode *targetNode) {
    if (!targetNode) return;

    if (targetNode == frontAnchor) frontAnchor = targetNode->nextNode;
    if (targetNode == rearAnchor)  rearAnchor  = targetNode->previousNode;

    if (targetNode->previousNode) targetNode->previousNode->nextNode = targetNode->nextNode;
    if (targetNode->nextNode)     targetNode->nextNode->previousNode = targetNode->previousNode;

    delete targetNode;
    totalDayCount--;
}

void DoublyLinkedList::truncateFromNode(DLLNode *targetNode) {
    if (!targetNode) return;

    DLLNode *current      = targetNode;
    DLLNode *prevBoundary = targetNode->previousNode;

    if (prevBoundary) {
        prevBoundary->nextNode = nullptr;
        rearAnchor             = prevBoundary;
    } else {
        frontAnchor = nullptr;
        rearAnchor  = nullptr;
    }

    while (current) {
        DLLNode *successor = current->nextNode;
        delete current;
        totalDayCount--;
        current = successor;
    }
}

DLLNode *DoublyLinkedList::locateNodeFromDate(const tm &referenceDate) const {
    tm cleanedRef = referenceDate;
    cleanedRef.tm_hour = 0; cleanedRef.tm_min = 0; cleanedRef.tm_sec = 0; cleanedRef.tm_isdst = -1;
    time_t refEpoch = mktime(&cleanedRef);

    DLLNode *current = frontAnchor;
    while (current) {
        tm cleanedCurrent = current->dailySession->scheduledDate;
        cleanedCurrent.tm_hour = 0; cleanedCurrent.tm_min = 0;
        cleanedCurrent.tm_sec  = 0; cleanedCurrent.tm_isdst = -1;
        time_t currentEpoch = mktime(&cleanedCurrent);

        if (currentEpoch == refEpoch) return current;
        current = current->nextNode;
    }
    return nullptr;
}

void DoublyLinkedList::display() const {
    if (!frontAnchor) {
        cout << "Study roadmap scheduler sequence is empty.\n";
        return;
    }
    DLLNode *current = frontAnchor;
    int indexCounter = 1;
    while (current) {
        current->dailySession->render(indexCounter++);
        current = current->nextNode;
    }
}

void DoublyLinkedList::displayReverse() const {
    if (!rearAnchor) {
        cout << "Study roadmap scheduler sequence is empty.\n";
        return;
    }
    DLLNode *current = rearAnchor;
    int indexCounter = totalDayCount;
    while (current) {
        current->dailySession->render(indexCounter--);
        current = current->previousNode;
    }
}

bool DoublyLinkedList::serialize(const string &filePath) const {
    ofstream out(filePath);
    if (!out.is_open()) return false;

    out << totalDayCount << "\n";
    DLLNode *current = frontAnchor;
    while (current) {
        current->dailySession->serialize(out);
        current = current->nextNode;
    }
    return true;
}

bool DoublyLinkedList::deserialize(const string &filePath,
                                   Topic * (*topicLookup)(int topicId, void *ctx),
                                   void *lookupContext,
                                   float dailyHourLimit,
                                   int sessionIdStart) {
    ifstream in(filePath);
    if (!in.is_open()) return false;

    DLLNode *current = frontAnchor;
    while (current) {
        DLLNode *successor = current->nextNode;
        delete current;
        current = successor;
    }
    frontAnchor   = nullptr;
    rearAnchor    = nullptr;
    totalDayCount = 0;

    int expectedDays = 0;
    in >> expectedDays;

    int sessionId = sessionIdStart;

    for (int dayIdx = 0; dayIdx < expectedDays; ++dayIdx) {
        long long epochValue = 0;
        float savedHours     = 0.0f;
        int   topicCount     = 0;
        int   statusInt      = 0;
        float savedActual    = 0.0f;
        int   savedFocus     = 0;

        in >> epochValue >> savedHours >> topicCount >> statusInt >> savedActual >> savedFocus;

        time_t epochTime = static_cast<time_t>(epochValue);
        tm restoredDate{};
        tm* tmp = localtime(&epochTime);
        if (tmp) restoredDate = *tmp;

        auto *session = new DailySession(restoredDate, sessionId++,
                                         dailyHourLimit, SessionType::Regular);

        vector<int>   topicIds(topicCount);
        for (int t = 0; t < topicCount; ++t) in >> topicIds[t];

        vector<float> savedAllocations(topicCount, -1.0f);
        for (int t = 0; t < topicCount; ++t) in >> savedAllocations[t];

        for (int t = 0; t < topicCount; ++t) {
            Topic *topic = topicLookup(topicIds[t], lookupContext);
            if (topic)
                session->assignTopic(topic, savedAllocations[t]);
            else
                cerr << "[StudyPlanList::deserialize] Warning: "
                        "topic id " << topicIds[t] << " not found.\n";
        }

        if (session->sessionController) {
            session->sessionController->restoreState(
                static_cast<SessionStatus>(statusInt), savedActual, savedFocus);
        }

        appendDailySession(session);
    }
    return true;
}

// ============================================================================
// 8. IMPLEMENTATION: PlannerStats
// ============================================================================

PlannerStats::PlannerStats(const DoublyLinkedList& plan, const Student* student)
    : totalSessions(0), completedSessions(0), missedSessions(0),
      totalFocusScore(0.f), currentStreak(0), maxStreak(0) {

    for (int i = 0; i < student->subjectCount; ++i) {
        SubjectStats ss;
        ss.subjectId   = student->subjects[i]->id;
        ss.subjectName = student->subjects[i]->name;
        ss.topicsTotal = student->subjects[i]->topicCount;
        for (int j = 0; j < student->subjects[i]->topicCount; ++j)
            if (student->subjects[i]->topics[j]->completed)
                ++ss.topicsCompleted;
        subjectStats.push_back(ss);
    }

    const DLLNode* cur = plan.getFrontNode();
    int runMissed = 0;

    while (cur) {
        const StudySessionManager* mgr = cur->dailySession->sessionController;
        if (!mgr) { cur = cur->nextNode; continue; }

        ++totalSessions;
        SessionStatus st = mgr->getStatus();

        if (st == SessionStatus::Completed) {
            ++completedSessions;
            totalFocusScore += static_cast<float>(mgr->getFocusScore());

            if (runMissed > maxStreak) maxStreak = runMissed;
            runMissed = 0;

            float sessionAllocatedTotal = 0.0f;
            for (int t = 0; t < cur->dailySession->assignedTopicCount; ++t) {
                sessionAllocatedTotal +=
                    mgr->getAllocatedHours(cur->dailySession->assignedTopics[t]->id);
            }

            for (int t = 0; t < cur->dailySession->assignedTopicCount; ++t) {
                int sId = cur->dailySession->assignedTopics[t]->subjectId;
                int idx = subjectIndexFor(sId);
                if (idx == -1) continue;

                float topicAllocated =
                    mgr->getAllocatedHours(cur->dailySession->assignedTopics[t]->id);

                if (sessionAllocatedTotal > 0.0f) {
                    subjectStats[idx].hoursStudied +=
                        mgr->getActualHours() * (topicAllocated / sessionAllocatedTotal);
                } else {
                    subjectStats[idx].hoursStudied +=
                        mgr->getActualHours() / cur->dailySession->assignedTopicCount;
                }
            }
        }
        else if (st == SessionStatus::Missed) {
            ++missedSessions;
            ++runMissed;
        }
        else {
            if (runMissed > maxStreak) maxStreak = runMissed;
            runMissed = 0;
        }

        cur = cur->nextNode;
    }

    if (runMissed > maxStreak) maxStreak = runMissed;
    currentStreak = runMissed;
}

float PlannerStats::averageFocusScore() {
    if (completedSessions == 0) return 0.f;
    return totalFocusScore / static_cast<float>(completedSessions);
}

float PlannerStats::onTimeCompletionRate() {
    if (totalSessions == 0) return 1.f;
    return static_cast<float>(completedSessions) / static_cast<float>(totalSessions);
}

int PlannerStats::missedSessionStreak()  { return currentStreak; }
int PlannerStats::longestMissedStreak()  { return maxStreak; }

string PlannerStats::bar(float ratio, int width) {
    if (ratio < 0.f) ratio = 0.f;
    if (ratio > 1.f) ratio = 1.f;
    int filled = static_cast<int>(ratio * static_cast<float>(width));
    string b = "[";
    for (int i = 0; i < width; ++i) b += (i < filled ? "#" : "-");
    b += "]";
    return b;
}

void PlannerStats::print() {
    cout << "\n=========== PERFORMANCE ANALYSIS SYSTEM ===========\n";
    cout << "Aggregated Schedule Nodes ::    " << totalSessions    << "\n";
    cout << "Completed Checkpoints     ::    " << completedSessions << "\n";
    cout << "Deficient/Missed Nodes    ::    " << missedSessions   << "\n";

    cout << fixed << setprecision(1);
    cout << "Completion Ratio          ::    "
         << onTimeCompletionRate() * 100.f << "%  "
         << bar(onTimeCompletionRate()) << "\n";
    cout << "Avg focus score           ::    "
         << averageFocusScore() << "/100  "
         << bar(averageFocusScore() / 100.f) << "\n";
    cout << "Missed Streak(Current)    ::    " << currentStreak << " session(s)\n";
    cout << "Missed Streak(Long term)  ::    " << maxStreak     << " session(s)\n";

    cout << "\n Hours Studied per Subject:\n";
    for (auto& ss : subjectStats) {
        cout << "Subject ID      : " << ss.subjectId;
        cout << "\nSubject Name  : " << ss.subjectName;
        cout << "\nHours         : " << ss.hoursStudied;
        cout << "\nTopics        = " << ss.topicsCompleted << " / " << ss.topicsTotal;
        if (ss.topicsTotal > 0)
            cout << bar(static_cast<float>(ss.topicsCompleted) /
                        static_cast<float>(ss.topicsTotal));
        cout << "\n";
    }
    cout << "\n";
}

int PlannerStats::subjectIndexFor(int subjectId) const {
    for (int i = 0; i < (int)subjectStats.size(); ++i)
        if (subjectStats[i].subjectId == subjectId) return i;
    return -1;
}

// ============================================================================
// 9. IMPLEMENTATION: PlannerEngine
// ============================================================================

PlannerEngine::PlannerEngine(Student* student)
    : student(student), heap(nullptr), nextSessionId(1), planStart{} {}

PlannerEngine::~PlannerEngine() {
    delete heap;
}

void PlannerEngine::buildGraph() {
    graph = Graph();
    buildSubjectIndex();

    for (int si = 0; si < student->subjectCount; si++) {
        Subject* sub = student->subjects[si];
        for (int ti = 0; ti < sub->topicCount; ti++) {
            Topic* t = sub->topics[ti];
            try {
                graph.addNode(t->id, t->name);
            }
            catch (const invalid_argument& e) {
                cerr << "[Warning] buildGraph addNode: " << e.what() << "\n";
            }
        }
    }

    for (int si = 0; si < student->subjectCount; si++) {
        Subject* sub = student->subjects[si];
        for (int ti = 0; ti < sub->topicCount; ti++) {
            Topic* t = sub->topics[ti];
            for (int pi = 0; pi < t->prereqCount; pi++) {
                int preId = t->prereqIds[pi];
                Topic* pRef = student->findTopic(preId);
                int weight = (pRef) ? static_cast<int>(pRef->estimatedHours) : 1;
                try {
                    graph.addEdge(preId, t->id, weight);
                }
                catch (const invalid_argument& e) {
                    cerr << "[Warning] Prereq error (" << preId << "->" << t->id
                         << "): " << e.what() << "\n";
                }
            }
        }
    }
}


void PlannerEngine::buildPlan(const tm& today) {
    buildGraph();

    vector<string> expired;
    for (int si = 0; si < student->subjectCount; ++si) {
        Subject* sub = student->subjects[si];
        if (sub->daysUntilExam(today) < 0) {
            expired.push_back("\"" + sub->name + "\"");
        }
    }
    if (!expired.empty()) {
        string msg = "buildPlan: the following subject(s) have already passed their exam date: ";
        for (int i = 0; i < (int)expired.size(); ++i) {
            msg += expired[i];
            if (i + 1 < (int)expired.size()) msg += ", ";
        }
        msg += ". Please remove them or correct their exam dates before building a plan.";
        throw runtime_error(msg);
    }

    if (plan.getFrontNode()) {
        plan.truncateFromNode(plan.getFrontNode());
    }
    sessionCache.clear();
    nextSessionId = 1;

    if (graph.hasCycle()) {
        throw runtime_error("PlannerEngine::buildPlan — Cyclic dependencies caught. Blocked.");
    }

    vector<int> topoOrder = graph.topologicalSort();
    planStart = today;

    resetHeap();
    loadHeap(topoOrder, today);


    refreshPriorities(today);

    std::set<int> alreadyPlaced;
    packSessions(today, alreadyPlaced);
    recomputeRequiredFlags();
}

void PlannerEngine::refreshPriorities(const tm& asOf) {
    if (!heap) return;
    heap->refreshPriorities([this, &asOf](int topicId, float /*currentPriority*/) -> float {
        Topic* t = student->findTopic(topicId);
        if (!t) return 0.0f;
        int daysLeft    = daysForTopic(t, asOf);
        int donePrereqs = student->countCompletedPrereqs(t);
        return t->calculatePriority(daysLeft, donePrereqs);
    });
}

string PlannerEngine::describeCompletionResult(CompletionResult r) {
    switch (r) {
        case CompletionResult::Success:              return "Topic marked as done.";
        case CompletionResult::AlreadyCompleted:     return "Topic was already marked done — no change made.";
        case CompletionResult::BlockedByPrerequisite:return "Cannot mark this topic done: one or more prerequisites are not completed yet.";
        case CompletionResult::TopicNotFound:        return "No topic with this id exists.";
    }
    return "Unknown result.";
}


CompletionResult PlannerEngine::markTopicDone(int topicId, const tm& today) {
    Topic* t = student->findTopic(topicId);
    if (!t)          return CompletionResult::TopicNotFound;
    if (t->completed) return CompletionResult::AlreadyCompleted;

    if (!student->allPrerequisitesCompleted(t))
        return CompletionResult::BlockedByPrerequisite;

    t->completed = true;

    // Just propagate completion to every session that references this topic.
    // Future days are left exactly as planned — marking a topic done should
    // never delete, merge, or reshuffle days that haven't happened yet.
    DLLNode* current = plan.getFrontNode();
    while (current) {
        StudySessionManager* mgr = current->dailySession->sessionController;
        if (mgr && mgr->hasTopic(topicId)) {
            SessionStatus st = mgr->getStatus();
            // A session sitting in Planned has simply never been started yet —
            // ticking off one of its topics is a clear signal that work on it
            // has begun, so auto-start it rather than leaving the dashboard
            // permanently showing "Planned" while topics quietly get done.
            if (st == SessionStatus::Planned) {
                mgr->startSession(today);
                st = SessionStatus::InProgress;
            }
            if (st == SessionStatus::InProgress || st == SessionStatus::Completed) {
                mgr->markTopicDone(topicId, today);
            }
        }
        current = current->nextNode;
    }

    rebuildSessionCache();
    return CompletionResult::Success;
}

void PlannerEngine::startSession(int sessionId, const tm& startTime) {
    StudySessionManager* mgr = findManager(sessionId);
    if (mgr) mgr->startSession(startTime);
}

void PlannerEngine::completeSession(int sessionId, const tm& endTime,
                                    float actualHours, int focusScore) {
    StudySessionManager* mgr = findManager(sessionId);
    if (mgr) mgr->completeSession(endTime, actualHours, focusScore);
}

void PlannerEngine::addSessionNote(int sessionId, const tm& timestamp, const string& text) {
    StudySessionManager* mgr = findManager(sessionId);
    if (mgr) mgr->addNote(timestamp, text);
}

void PlannerEngine::auditMissedSessions(const tm& today) {
    DLLNode* cur = plan.getFrontNode();
    while (cur) {
        if (cur->dailySession && cur->dailySession->sessionController) {
            if (cur->dailySession->sessionController->isMissed(today))
                cur->dailySession->sessionController->markMissed();
        }
        cur = cur->nextNode;
    }
}

void PlannerEngine::markSessionMissed(int sessionId) {
    StudySessionManager* mgr = findManager(sessionId);
    if (mgr) mgr->markMissed();
}

void PlannerEngine::undoSessionStatus(int sessionId) {
    StudySessionManager* mgr = findManager(sessionId);
    if (mgr) mgr->revertStatus();
}

bool PlannerEngine::undoTopicDone(int topicId, const tm& today) {
    (void)today;
    Topic* t = student->findTopic(topicId);
    if (!t || !t->completed) return false;

    t->completed = false;

    DLLNode* current = plan.getFrontNode();
    while (current) {
        StudySessionManager* mgr = current->dailySession->sessionController;
        if (mgr) mgr->undoTopic(topicId);
        current = current->nextNode;
    }
    return true;
}

void PlannerEngine::displayPlan() const         { plan.display(); }
void PlannerEngine::displayReverse() const      { plan.displayReverse(); }

void PlannerEngine::displaySessionDetail(int sessionId) const {
    StudySessionManager* mgr = findManager(sessionId);
    if (mgr) mgr->printDetailed();
    else cout << "Session ID " << sessionId << " not found inside current runtime state.\n";
}

void PlannerEngine::displayAllSummaries() const {
    cout << "\n=== Current Active Chronological Schedule Roadmap ===\n";
    DLLNode* cur = plan.getFrontNode();
    while (cur) {
        if (cur->dailySession && cur->dailySession->sessionController)
            cur->dailySession->sessionController->printSummary();
        cur = cur->nextNode;
    }
}

void PlannerEngine::displayStats() const {
    PlannerStats stats(plan, student);
    stats.print();
}

bool PlannerEngine::saveToFile(const string& filePath) const {
    return plan.serialize(filePath);
}

static Topic* globalTopicLookup(int topicId, void* ctx) {
    auto* engine = static_cast<PlannerEngine*>(ctx);
    if (!engine || !engine->studentRef()) return nullptr;
    return engine->studentRef()->findTopic(topicId);
}

bool PlannerEngine::loadFromFile(const string& filePath) {
    // The reloaded plan references topics that live on `student`. Make sure
    // the prerequisite graph reflects that exact roster *before* loading —
    // without this, a later markTopicDone()/buildPlan() call would silently
    // operate on an empty, never-built graph (topologicalSort() on it just
    // returns nothing, so newly-eligible topics never get rescheduled).
    buildGraph();

    bool ok = plan.deserialize(filePath, globalTopicLookup, this,
                               student->dailyHoursAvailable, 1);
    if (ok) {
        rebuildSessionCache();
        resetHeap();

        // Continue session-id numbering after the highest id we just loaded,
        // so any future packSessions() call can't collide with restored ids.
        int maxSid = 0;
        DLLNode* cur = plan.getFrontNode();
        while (cur) {
            if (cur->dailySession && cur->dailySession->sessionController)
                maxSid = std::max(maxSid, cur->dailySession->sessionController->getSessionId());
            cur = cur->nextNode;
        }
        nextSessionId = maxSid + 1;
        recomputeRequiredFlags();
    }
    return ok;
}

int PlannerEngine::getRemainingTopicCount() const {
    return heap ? heap->getSize() : 0;
}

void PlannerEngine::buildSubjectIndex() {
    subjectIndex.clear();
    for (int si = 0; si < student->subjectCount; ++si) {
        Subject* sub = student->subjects[si];
        for (int ti = 0; ti < sub->topicCount; ++ti)
            subjectIndex[sub->topics[ti]->id] = sub;
    }
}

void PlannerEngine::loadHeap(const vector<int>& topoOrder, const tm& asOf) {
    for (int tId : topoOrder) {
        Topic* t = student->findTopic(tId);
        if (t && !t->completed) {
            int daysLeft    = daysForTopic(t, asOf);
            int donePrereqs = student->countCompletedPrereqs(t);
            t->priority = t->calculatePriority(daysLeft, donePrereqs);
            if (heap) heap->insert(t);
        }
    }
}



void PlannerEngine::packSessions(tm startDate, std::set<int>& alreadyPlaced,
                                  const std::unordered_map<int, float>& initialRemainingHours) {
    if (!heap) return;
    tm currentDay = startDate;

    // Hours still left to schedule for a topic that didn't fit in one day.
    // Without this, a topic bigger than the daily budget got truncated to
    // the budget and treated as "fully scheduled" — the rest of its hours
    // were silently dropped instead of rolling onto a later day.
    // Seeded from initialRemainingHours so topics that were already partially
    // assigned in a kept (untouched) session resume with only their leftover
    // hours instead of starting over or vanishing from the plan entirely.
    std::unordered_map<int, float> remainingHours(initialRemainingHours);

    auto isEligible = [this, &alreadyPlaced](int topicId) -> bool {
        Topic* candidate = student->findTopic(topicId);
        if (!candidate) return false;
        for (int i = 0; i < candidate->prereqCount; ++i) {
            int preId = candidate->prereqIds[i];
            Topic* pre = student->findTopic(preId);
            bool preSatisfied = (pre && pre->completed) || alreadyPlaced.count(preId) > 0;
            if (!preSatisfied) return false;
        }
        return true;
    };

    while (!heap->isEmpty()) {
        auto* daySession = new DailySession(currentDay, nextSessionId++,
                                            student->dailyHoursAvailable);

        while (!heap->isEmpty()) {
            Topic* urgentTopic = heap->extractMinEligible(isEligible);
            if (!urgentTopic) break;

            auto remIt = remainingHours.find(urgentTopic->id);
            float remaining = (remIt != remainingHours.end())
                ? remIt->second
                : urgentTopic->estimatedHours;

            float spaceLeft = student->dailyHoursAvailable - daySession->cumulativeHours;
            if (spaceLeft <= 0.0f) {
                // Today is already full; this topic waits for tomorrow untouched.
                heap->insert(urgentTopic);
                break;
            }

            float effectiveHours = (remaining > spaceLeft) ? spaceLeft : remaining;
            float leftover = remaining - effectiveHours;
            bool isFinalChunk = !(leftover > 0.001f);
            daySession->assignTopic(urgentTopic, effectiveHours, isFinalChunk);

            if (leftover > 0.001f) {
                // Doesn't fully fit today — keep the rest queued for a future
                // day instead of marking the topic done early.
                remainingHours[urgentTopic->id] = leftover;
                heap->insert(urgentTopic);
                break; // today's budget is now exhausted by this topic
            } else {
                remainingHours.erase(urgentTopic->id);
                alreadyPlaced.insert(urgentTopic->id);
            }
        }

        if (daySession->assignedTopicCount > 0) {
            plan.appendDailySession(daySession);
            if (daySession->sessionController) {
                sessionCache[daySession->sessionController->getSessionId()] =
                    daySession->sessionController;
            }
        } else {
            delete daySession;
            break;
        }

        currentDay = advanceDay(currentDay);
    }
}

void PlannerEngine::recomputeRequiredFlags() {
    // Pass 1: walking front-to-back (chronological order), keep overwriting
    // the "last session seen" for each topic — once done, it holds each
    // topic's final occurrence in the plan.
    std::unordered_map<int, StudySessionManager*> lastSessionForTopic;
    DLLNode* cur = plan.getFrontNode();
    while (cur) {
        DailySession* ds = cur->dailySession;
        if (ds && ds->sessionController) {
            for (int i = 0; i < ds->assignedTopicCount; ++i) {
                lastSessionForTopic[ds->assignedTopics[i]->id] = ds->sessionController;
            }
        }
        cur = cur->nextNode;
    }

    // Pass 2: a topic only blocks completion of the ONE session that holds
    // its final occurrence; every earlier session containing the same
    // (split) topic is freed from requiring it.
    cur = plan.getFrontNode();
    while (cur) {
        DailySession* ds = cur->dailySession;
        if (ds && ds->sessionController) {
            for (int i = 0; i < ds->assignedTopicCount; ++i) {
                int tid = ds->assignedTopics[i]->id;
                bool isLast = (lastSessionForTopic[tid] == ds->sessionController);
                ds->sessionController->setRequiredForCompletion(tid, isLast);
            }
        }
        cur = cur->nextNode;
    }
}

void PlannerEngine::rebuildSessionCache() {
    sessionCache.clear();
    DLLNode* cur = plan.getFrontNode();
    while (cur) {
        DailySession* ds = cur->dailySession;
        if (ds && ds->sessionController) {
            int id = ds->sessionController->getSessionId();
            sessionCache[id] = ds->sessionController;
        }
        cur = cur->nextNode;
    }
}

void PlannerEngine::resetHeap() {
    delete heap;
    heap = new MinHeap(student->totalTopics() + 1, student->maxTopicId());
}

tm PlannerEngine::advanceDay(const tm& date) {
    tm next = date;
    next.tm_mday += 1;
    mktime(&next);
    return next;
}

Subject* PlannerEngine::subjectOf(int topicId) const {
    auto it = subjectIndex.find(topicId);
    return (it != subjectIndex.end()) ? it->second : nullptr;
}

int PlannerEngine::daysForTopic(const Topic* t, const tm& asOf) const {
    Subject* sub = subjectOf(t->id);
    if (!sub) return DEFAULT_DAYS_FALLBACK;
    int days = sub->daysUntilExam(asOf);
    return (days < 0) ? 0 : days;
}

StudySessionManager* PlannerEngine::findManager(int sessionId) const {
    auto it = sessionCache.find(sessionId);
    return (it != sessionCache.end()) ? it->second : nullptr;
}