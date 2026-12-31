/*
 * ExamHall backend
 *
 * Reading order
 *   1. Data structures and saved sessions
 *   2. Search indexes and the conflict graph
 *   3. Seat allocation and the waiting queue
 *   4. Form and CSV reading
 *   5. Website actions
 *   6. JSON responses and the local HTTP server
 *
 * The website calls this program when a user clicks a button. The program
 * updates the current session, saves it and returns the new state as JSON.
 */

#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <unistd.h>
typedef int SOCKET;
#define INVALID_SOCKET (-1)
#define closesocket close
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>
#include <time.h>
#include <stdarg.h>

/* Resource bounds can be increased here. Layouts are configured at runtime. */
#define MAX_VENUES 64
#define MAX_HALLS 128
#define MAX_STUDENTS 2048
#define MAX_SEATS_PER_HALL 512
#define MAX_PAIRS 1024
#define MAX_EVENTS 512
#define MAX_SESSIONS 24
#define VERSION 5
typedef struct
{
    char name[64];
} Venue;
typedef struct
{
    /* A hall belongs to a venue. Seat indexes start at 0. */
    char name[64];
    int venue, rows, cols;
    unsigned char blocked[MAX_SEATS_PER_HALL];
} Hall;
typedef struct
{
    /* A student has a USN, a name and a department. */
    char usn[48], name[80], department[64];
    /* hall and seat are indexes. A value of -1 means no current seat. */
    int hall, seat, lastHall, lastSeat, absent;
    /* A nonzero number records when the student joined the waiting queue. */
    unsigned long long queue;
} Student;
typedef struct
{
    /* A restricted pair must not sit next to each other. */
    char a[48], b[48];
} Pair;
typedef struct
{
    /* History events link to the previous event by its index. */
    char time[32], message[160];
    int prev;
} Event;
typedef struct
{
    /* One session holds the records for one examination. */
    char name[80];
    int venueCount, hallCount, studentCount, pairCount, eventCount, consecutive, diagonal,
        balance;
    unsigned long long nextQueue;
    Venue venues[MAX_VENUES];
    Hall halls[MAX_HALLS];
    Student students[MAX_STUDENTS];
    Pair pairs[MAX_PAIRS];
    Event events[MAX_EVENTS];
} Session;
typedef struct
{
    char usn[48], venue[64], hall[64];
    /* Remember the last seat so the next allocation can choose another. */
    int row, col;
} LastSeat;
typedef struct
{
    /* All sessions are saved together in exam-data.bin. */
    int version, count, active, lastCount;
    Session sessions[MAX_SESSIONS];
    LastSeat last[MAX_SESSIONS * MAX_STUDENTS];
} Database;
static Database database;
static Session *currentSession;
static uint32_t randomState;
static char errorText[200];
static LastSeat previousRunSeats[MAX_STUDENTS];
static int allocationInProgress;

/* ---------- Saving sessions and recording history ---------- */
static uint32_t nextRandomNumber(void)
{
    randomState ^= randomState << 13;
    randomState ^= randomState >> 17;
    randomState ^= randomState << 5;
    return randomState;
}
static void shuffleOrder(int *a, int n)
{
    for (int i = n - 1; i > 0; i--)
    {
        int j = (int)(nextRandomNumber() % (i + 1)), t = a[i];
        a[i] = a[j];
        a[j] = t;
    }
}
static void setError(const char *m)
{
    snprintf(errorText, sizeof(errorText), "%s", m);
}
static void addHistoryEvent(const char *fmt, ...)
{
    if (currentSession->eventCount == MAX_EVENTS)
    {
        memmove(currentSession->events, currentSession->events + 1,
                (MAX_EVENTS - 1) * sizeof(Event));
        currentSession->eventCount--;
        for (int i = 0; i < currentSession->eventCount; i++)
        {
            currentSession->events[i].prev--;
        }
    }
    Event *e = &currentSession->events[currentSession->eventCount];
    e->prev = currentSession->eventCount - 1;
    currentSession->eventCount++;
    time_t now = time(NULL);
    struct tm *t = localtime(&now);
    strftime(e->time, sizeof(e->time), "%Y-%m-%d %H:%M", t);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->message, sizeof(e->message), fmt, ap);
    va_end(ap);
}
/* Save all sessions to disk. Keep the previous Windows file as a backup. */
static void saveDatabase(void)
{
    FILE *f = fopen("exam-data.tmp", "wb");
    if (!f)
    {
        setError("Could not save data.");
        return;
    }
    int ok = fwrite(&database, sizeof(database), 1, f) == 1;
    if (fclose(f) != 0)
    {
        ok = 0;
    }
    if (!ok)
    {
        setError("Could not save data.");
        return;
    }
#ifdef _WIN32
    /* Keep the previous file available if replacement fails. */
    remove("exam-data.bak");
    rename("exam-data.bin", "exam-data.bak");
#endif
    if (rename("exam-data.tmp", "exam-data.bin") != 0)
    {
#ifdef _WIN32
        rename("exam-data.bak", "exam-data.bin");
#endif
        setError("Could not replace saved data.");
    }
}
/* Start a new, empty examination session with the default rules. */
static void initializeSession(Session *p, const char *name)
{
    memset(p, 0, sizeof(*p));
    snprintf(p->name, sizeof(p->name), "%s", name);
    p->consecutive = 1;
    p->diagonal = 1;
    p->balance = 1;
    p->nextQueue = 1;
}
/* Read the saved file when the program starts, or create an empty session. */
static void loadDatabase(void)
{
    FILE *f = fopen("exam-data.bin", "rb");
    if (f)
    {
        int ok = fread(&database, sizeof(database), 1, f) == 1;
        fclose(f);
        if (ok && database.version == VERSION && database.count > 0 &&
            database.count <= MAX_SESSIONS && database.active >= 0 &&
            database.active < database.count)
        {
            currentSession = &database.sessions[database.active];
            return;
        }
    }
    memset(&database, 0, sizeof(database));
    database.version = VERSION;
    database.count = 1;
    initializeSession(&database.sessions[0], "Current examination");
    currentSession = &database.sessions[0];
}
/* Chained hash table and merge-sorted index for student lookup. */
#define BUCKETS 4093
/* ---------- Hash table, merge sort and conflict graph ---------- */
static int buckets[BUCKETS], chain[MAX_STUDENTS], sorted[MAX_STUDENTS], scratch[MAX_STUDENTS];
static void buildGraph(void);
/* Convert a USN into a hash-table bucket number. */
static unsigned hashUsn(const char *id)
{
    unsigned h = 5381;
    while (*id)
    {
        h = h * 33u + (unsigned char)*id++;
    }
    return h % BUCKETS;
}
/* Merge sort keeps a separate sorted list of student indexes. */
static void mergeSortStudentIndexes(int lo, int hi)
{
    if (hi - lo < 2)
    {
        return;
    }
    int mid = (lo + hi) / 2;
    mergeSortStudentIndexes(lo, mid);
    mergeSortStudentIndexes(mid, hi);
    int a = lo, b = mid, k = lo;
    while (a < mid && b < hi)
    {
        scratch[k++] = strcmp(currentSession->students[sorted[a]].usn,
                              currentSession->students[sorted[b]].usn) <= 0
                           ? sorted[a++]
                           : sorted[b++];
    }
    while (a < mid)
    {
        scratch[k++] = sorted[a++];
    }
    while (b < hi)
    {
        scratch[k++] = sorted[b++];
    }
    for (k = lo; k < hi; k++)
    {
        sorted[k] = scratch[k];
    }
}
/* graph[a][b] is 1 when students a and b must not sit next to each other. */
static unsigned char graph[MAX_STUDENTS][MAX_STUDENTS];
/* Rebuild the hash table, sorted index and conflict graph after edits. */
static void rebuildSearchIndexesAndGraph(void)
{
    for (int k = 0; k < BUCKETS; k++)
    {
        buckets[k] = -1;
    }
    for (int i = 0; i < currentSession->studentCount; i++)
    {
        unsigned h = hashUsn(currentSession->students[i].usn);
        chain[i] = buckets[h];
        buckets[h] = i;
        sorted[i] = i;
    }
    mergeSortStudentIndexes(0, currentSession->studentCount);
    memset(graph, 0, sizeof(graph));
    buildGraph();
}
/* Look up a student using the hash table and its linked index chains. */
static int findStudentByUsn(const char *id)
{
    for (int i = buckets[hashUsn(id)]; i >= 0; i = chain[i])
    {
        if (!strcmp(currentSession->students[i].usn, id))
        {
            return i;
        }
    }
    return -1;
}
/* Search the sorted student index by repeatedly halving the range. */
static int findStudentWithBinarySearch(const char *id)
{
    int lo = 0, hi = currentSession->studentCount;
    while (lo < hi)
    {
        int m = (lo + hi) / 2, c = strcmp(currentSession->students[sorted[m]].usn, id);
        if (!c)
        {
            return sorted[m];
        }
        if (c < 0)
        {
            lo = m + 1;
        }
        else
        {
            hi = m;
        }
    }
    return -1;
}
/* Return the student index in a seat, or -1 if the seat is empty. */
static int findSeatOccupant(int h, int c)
{
    for (int i = 0; i < currentSession->studentCount; i++)
    {
        if (currentSession->students[i].hall == h && currentSession->students[i].seat == c)
        {
            return i;
        }
    }
    return -1;
}

/* ---------- Seating rules and allocation ---------- */
/* Compare numeric suffixes with the same prefix, preserving leading zeros. */
static int consecutive(const char *a, const char *b)
{
    int i = (int)strlen(a), j = (int)strlen(b), n = i, m = j;
    while (i > 0 && isdigit((unsigned char)a[i - 1]))
    {
        i--;
    }
    while (j > 0 && isdigit((unsigned char)b[j - 1]))
    {
        j--;
    }
    if (i == n || j == m || i != j || strncmp(a, b, i) || n - i > 9 || m - j > 9)
    {
        return 0;
    }
    long x = atol(a + i), y = atol(b + j);
    return labs(x - y) == 1;
}
static void buildGraph(void)
{
    if (currentSession->consecutive)
    {
        for (int a = 0; a < currentSession->studentCount; a++)
        {
            for (int b = 0; b < a; b++)
            {
                if (consecutive(currentSession->students[a].usn,
                                currentSession->students[b].usn))
                {
                    graph[a][b] = graph[b][a] = 1;
                }
            }
        }
    }
    for (int k = 0; k < currentSession->pairCount; k++)
    {
        int a = findStudentByUsn(currentSession->pairs[k].a),
            b = findStudentByUsn(currentSession->pairs[k].b);
        if (a >= 0 && b >= 0)
        {
            graph[a][b] = graph[b][a] = 1;
        }
    }
}
static int conflict(int a, int b)
{
    return graph[a][b];
}
/* Find the most recently assigned seat for this USN across sessions. */
static LastSeat *findPreviousSeat(const char *usn)
{
    for (int k = 0; k < database.lastCount; k++)
    {
        if (!strcmp(database.last[k].usn, usn))
        {
            return &database.last[k];
        }
    }
    return NULL;
}
/* Save the latest seat so the next allocation can avoid repeating it. */
static void rememberSeat(int i, int h, int c)
{
    Student *p = &currentSession->students[i];
    Hall *a = &currentSession->halls[h];
    LastSeat *l = findPreviousSeat(p->usn);
    if (!l && database.lastCount < MAX_SESSIONS * MAX_STUDENTS)
    {
        l = &database.last[database.lastCount++];
    }
    if (!l)
    {
        return;
    }
    snprintf(l->usn, sizeof(l->usn), "%s", p->usn);
    snprintf(l->venue, sizeof(l->venue), "%s", currentSession->venues[a->venue].name);
    snprintf(l->hall, sizeof(l->hall), "%s", a->name);
    l->row = c / a->cols;
    l->col = c % a->cols;
}
/* Compare a stored seat with a seat in the current hall. */
static int matchesStoredSeat(const LastSeat *stored, int hallIndex, int seatIndex)
{
    if (stored == NULL || stored->usn[0] == '\0')
    {
        return 0;
    }

    Hall *hall = &currentSession->halls[hallIndex];
    const char *venueName = currentSession->venues[hall->venue].name;
    int row = seatIndex / hall->cols;
    int column = seatIndex % hall->cols;

    return strcmp(stored->venue, venueName) == 0 &&
           strcmp(stored->hall, hall->name) == 0 &&
           stored->row == row && stored->col == column;
}

/* Check students in the same hall for a forbidden neighbouring seat. */
static int hasConflictingNeighbor(int studentIndex, int hallIndex, int seatIndex)
{
    Hall *hall = &currentSession->halls[hallIndex];
    int row = seatIndex / hall->cols;
    int column = seatIndex % hall->cols;

    for (int otherIndex = 0; otherIndex < currentSession->studentCount; otherIndex++)
    {
        Student *other = &currentSession->students[otherIndex];
        if (otherIndex == studentIndex || other->hall != hallIndex || other->seat < 0)
        {
            continue;
        }

        int otherRow = other->seat / hall->cols;
        int otherColumn = other->seat % hall->cols;
        int rowDistance = abs(otherRow - row);
        int columnDistance = abs(otherColumn - column);
        int beside = rowDistance + columnDistance == 1;
        int diagonal = rowDistance == 1 && columnDistance == 1;
        int neighbors = beside || (currentSession->diagonal && diagonal);

        if (neighbors && conflict(studentIndex, otherIndex))
        {
            return 1;
        }
    }
    return 0;
}

/* A seat is allowed only when every seating rule passes. */
static int isSeatAllowed(int studentIndex, int hallIndex, int seatIndex, const LastSeat *last)
{
    Hall *hall = &currentSession->halls[hallIndex];
    Student *studentRecord = &currentSession->students[studentIndex];

    /* Blocked and occupied seats cannot be used. */
    if (hall->blocked[seatIndex] || findSeatOccupant(hallIndex, seatIndex) >= 0)
    {
        return 0;
    }

    /* Avoid the student's last seat, even if the hall was renamed. */
    if (studentRecord->lastHall == hallIndex && studentRecord->lastSeat == seatIndex)
    {
        return 0;
    }
    if (matchesStoredSeat(last, hallIndex, seatIndex))
    {
        return 0;
    }

    /* Backtracking must also avoid the seat from before this allocation run. */
    if (allocationInProgress &&
        matchesStoredSeat(&previousRunSeats[studentIndex], hallIndex, seatIndex))
    {
        return 0;
    }

    if (hasConflictingNeighbor(studentIndex, hallIndex, seatIndex))
    {
        return 0;
    }
    return 1;
}
/* Remove the current assignment and give the student a FIFO queue number. */
static void addToWaitingQueue(Student *p)
{
    p->hall = -1;
    p->seat = -1;
    if (!p->queue)
    {
        p->queue = currentSession->nextQueue++;
    }
}
/* Return the fraction of usable seats that already have a student. */
static double getHallLoad(int hallIndex)
{
    Hall *hall = &currentSession->halls[hallIndex];
    int usableSeats = 0;
    int seatedStudents = 0;

    for (int seat = 0; seat < hall->rows * hall->cols; seat++)
    {
        if (!hall->blocked[seat])
        {
            usableSeats++;
        }
    }
    for (int student = 0; student < currentSession->studentCount; student++)
    {
        if (currentSession->students[student].hall == hallIndex)
        {
            seatedStudents++;
        }
    }
    if (usableSeats == 0)
    {
        return 0;
    }
    return (double)seatedStudents / usableSeats;
}

/* Insertion sort: put the less occupied halls at the front of the list. */
static void sortHallsByLoad(int hallOrder[], int hallCount)
{
    double load[MAX_HALLS];
    for (int hall = 0; hall < hallCount; hall++)
    {
        load[hall] = getHallLoad(hall);
    }
    for (int i = 1; i < hallCount; i++)
    {
        int hallToInsert = hallOrder[i];
        int position = i;
        while (position > 0 && load[hallOrder[position - 1]] > load[hallToInsert])
        {
            hallOrder[position] = hallOrder[position - 1];
            position--;
        }
        hallOrder[position] = hallToInsert;
    }
}

/* Try halls and seats in a shuffled order. Return 1 when a seat is found. */
static int findAvailableSeat(int studentIndex, int *foundHall, int *foundSeat)
{
    LastSeat *last = findPreviousSeat(currentSession->students[studentIndex].usn);
    int hallOrder[MAX_HALLS], seatOrder[MAX_SEATS_PER_HALL];
    for (int h = 0; h < currentSession->hallCount; h++)
    {
        hallOrder[h] = h;
    }
    shuffleOrder(hallOrder, currentSession->hallCount);
    if (currentSession->balance)
    {
        sortHallsByLoad(hallOrder, currentSession->hallCount);
    }
    for (int h = 0; h < currentSession->hallCount; h++)
    {
        int hallIndex = hallOrder[h];
        Hall *hall = &currentSession->halls[hallIndex];
        int seatCount = hall->rows * hall->cols;
        for (int seat = 0; seat < seatCount; seat++)
        {
            seatOrder[seat] = seat;
        }
        shuffleOrder(seatOrder, seatCount);
        for (int seat = 0; seat < seatCount; seat++)
        {
            int seatIndex = seatOrder[seat];
            if (isSeatAllowed(studentIndex, hallIndex, seatIndex, last))
            {
                *foundHall = hallIndex;
                *foundSeat = seatIndex;
                return 1;
            }
        }
    }
    return 0;
}
/* Record a successful assignment and remove the student from the queue. */
static void assignSeat(int i, int h, int c)
{
    Student *p = &currentSession->students[i];
    p->hall = p->lastHall = h;
    p->seat = p->lastSeat = c;
    p->queue = 0;
    rememberSeat(i, h, c);
}
/* Find and assign one valid seat. Return 0 if no seat fits. */
static int tryAssignStudent(int i)
{
    int h, c;
    if (!findAvailableSeat(i, &h, &c))
    {
        return 0;
    }
    assignSeat(i, h, c);
    return 1;
}
/* One-level backtracking during a full allocation. Existing plans are left
   untouched when an attendance change processes the queue. */
/* Try moving one seated student when a direct assignment cannot be made. */
static int tryRelocateStudent(int i)
{
    /* Try one move at a time. If it fails, restore the original seat. */
    int candidates[MAX_STUDENTS], n = 0, attempts = 0;
    for (int j = 0; j < currentSession->studentCount; j++)
    {
        if (currentSession->students[j].hall >= 0)
        {
            candidates[n++] = j;
        }
    }
    shuffleOrder(candidates, n);
    for (int k = 0; k < n && attempts < 32; k++)
    {
        int j = candidates[k];
        Student *q = &currentSession->students[j], *p = &currentSession->students[i];
        int h = q->hall, c = q->seat;
        q->hall = q->seat = -1;
        for (int trial = 0; trial < 8 && attempts < 32; trial++)
        {
            int incomingHall, incomingSeat, otherHall, otherSeat;
            attempts++;
            if (!findAvailableSeat(i, &incomingHall, &incomingSeat))
            {
                break;
            }
            p->hall = incomingHall;
            p->seat = incomingSeat;
            if (findAvailableSeat(j, &otherHall, &otherSeat))
            {
                assignSeat(i, incomingHall, incomingSeat);
                assignSeat(j, otherHall, otherSeat);
                return 1;
            }
            p->hall = p->seat = -1;
        }
        q->hall = h;
        q->seat = c;
    }
    return 0;
}
/* Process the queue in arrival order. Students without a valid seat stay waiting. */
static int allocateWaitingStudents(void)
{
    int list[MAX_STUDENTS], n = 0, placed = 0;
    for (int i = 0; i < currentSession->studentCount; i++)
    {
        if (currentSession->students[i].queue && !currentSession->students[i].absent)
        {
            list[n++] = i;
        }
    }
    /* Sort by queue number so older requests are tried first. */
    for (int i = 1; i < n; i++)
    {
        int v = list[i], j = i;
        while (j > 0 &&
               currentSession->students[list[j - 1]].queue > currentSession->students[v].queue)
        {
            list[j] = list[j - 1];
            j--;
        }
        list[j] = v;
    }
    for (int k = 0; k < n; k++)
    {
        placed += tryAssignStudent(list[k]);
    }
    return placed;
}
/* Apply new identifier or pair constraints without leaving adjacent conflicts. */
/* Release conflicting assignments after a USN or restricted pair changes. */
static void resolveSeatingConflicts(void)
{
    rebuildSearchIndexesAndGraph();
    for (int i = 0; i < currentSession->studentCount; i++)
    {
        for (int j = 0; j < i; j++)
        {
            Student *a = &currentSession->students[i], *b = &currentSession->students[j];
            if (a->hall < 0 || a->hall != b->hall || !conflict(i, j))
            {
                continue;
            }
            int cols = currentSession->halls[a->hall].cols;
            int dr = abs(a->seat / cols - b->seat / cols),
                dc = abs(a->seat % cols - b->seat % cols);
            if (dr + dc == 1 || (currentSession->diagonal && dr == 1 && dc == 1))
            {
                addToWaitingQueue(a);
            }
        }
    }
    allocateWaitingStudents();
}
/* Release old assignments, shuffle students and assign valid seats. */
static void generateSeatingPlan(void)
{
    int list[MAX_STUDENTS], n = 0;
    /* Remember the old seats before clearing the current assignments. */
    allocationInProgress = 1;
    for (int i = 0; i < currentSession->studentCount; i++)
    {
        LastSeat *old = findPreviousSeat(currentSession->students[i].usn);
        if (old)
        {
            previousRunSeats[i] = *old;
        }
        else
        {
            memset(&previousRunSeats[i], 0, sizeof(LastSeat));
        }
    }
    for (int i = 0; i < currentSession->studentCount; i++)
    {
        Student *p = &currentSession->students[i];
        if (!p->absent)
        {
            p->hall = p->seat = -1;
            p->queue = 0;
            list[n++] = i;
        }
    }
    /* Shuffle the students so repeated runs do not always start in USN order. */
    shuffleOrder(list, n);
    for (int k = 0; k < n; k++)
    {
        addToWaitingQueue(&currentSession->students[list[k]]);
    }
    /* First try the simple approach, then try moving one student if needed. */
    int placed = allocateWaitingStudents();
    for (int k = 0; k < n; k++)
    {
        int i = list[k];
        if (currentSession->students[i].queue && tryRelocateStudent(i))
        {
            placed++;
        }
    }
    allocationInProgress = 0;
    addHistoryEvent("Allocation run: %d seated, %d waiting", placed, n - placed);
}
/* ---------- Small text and form helpers ---------- */
static void copyText(char *dst, size_t n, const char *v)
{
    snprintf(dst, n, "%s", v);
}
static int parseInteger(const char *v, int max)
{
    char *end;
    long x = strtol(v, &end, 10);
    return *v && !*end && x >= 0 && x < max ? (int)x : -1;
}
static int parsePositiveInteger(const char *v)
{
    int x = parseInteger(v, MAX_SEATS_PER_HALL + 1);
    return x > 0 ? x : -1;
}
static void makeUppercase(char *v)
{
    for (; *v; v++)
    {
        *v = (char)toupper((unsigned char)*v);
    }
}
/* Move students from a removed hall to the queue and adjust hall indexes. */
static void removeHallAssignments(int h)
{
    for (int i = 0; i < currentSession->studentCount; i++)
    {
        Student *p = &currentSession->students[i];
        if (p->hall == h)
        {
            addToWaitingQueue(p);
        }
        else if (p->hall > h)
        {
            p->hall--;
        }
        if (p->lastHall == h)
        {
            p->lastHall = -1;
            p->lastSeat = -1;
        }
        else if (p->lastHall > h)
        {
            p->lastHall--;
        }
    }
}
typedef struct
{
    char key[40], value[256];
} Field;
static Field fields[32];
static int nf;
static int hexDigitValue(char c)
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    c = (char)tolower((unsigned char)c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}
/* Convert a browser form value back into ordinary text. */
static void decodeFormValue(char *out, size_t n, const char *in)
{
    size_t k = 0;
    while (*in && k + 1 < n)
    {
        if (*in == '%' && in[1] && in[2] && hexDigitValue(in[1]) >= 0 &&
            hexDigitValue(in[2]) >= 0)
        {
            out[k++] = (char)(hexDigitValue(in[1]) * 16 + hexDigitValue(in[2]));
            in += 3;
        }
        else
        {
            out[k++] = *in == '+' ? ' ' : *in;
            in++;
        }
    }
    out[k] = 0;
}
/* Split a browser form into key and value pairs. */
static void parseFormData(char *body)
{
    nf = 0;
    char *p = strtok(body, "&");
    while (p && nf < 32)
    {
        char *eq = strchr(p, '=');
        if (eq)
        {
            *eq++ = 0;
            decodeFormValue(fields[nf].key, sizeof(fields[nf].key), p);
            decodeFormValue(fields[nf].value, sizeof(fields[nf].value), eq);
            nf++;
        }
        p = strtok(NULL, "&");
    }
}
static const char *getFormValue(const char *key)
{
    for (int i = 0; i < nf; i++)
    {
        if (!strcmp(fields[i].key, key))
        {
            return fields[i].value;
        }
    }
    return "";
}
static int lookupIndex = -1;
static int importAdded, importSkipped;
/* A preview is temporary and never written to the saved database. */
static Session previewSession;
static LastSeat *previewLast;
static int previewLastCount, previewValid, previewActive;
/* Free the temporary preview. The saved plan is untouched. */
static void clearPreview(void)
{
    previewValid = 0;
    free(previewLast);
    previewLast = NULL;
    previewLastCount = 0;
}
/* Generate a plan on a temporary copy, then restore the live session. */
static int createPreview(void)
{
    clearPreview();
    if (!currentSession->hallCount || !currentSession->studentCount)
    {
        setError("Add students and halls first.");
        return 0;
    }
    /* Save the current state in memory before generating a proposal. */
    Session *original = malloc(sizeof(Session));
    LastSeat *old =
        database.lastCount ? malloc((size_t)database.lastCount * sizeof(LastSeat)) : NULL;
    if (!original || (database.lastCount && !old))
    {
        free(original);
        free(old);
        setError("Not enough memory for preview.");
        return 0;
    }
    *original = *currentSession;
    int oldCount = database.lastCount;
    if (oldCount)
    {
        memcpy(old, database.last, (size_t)oldCount * sizeof(LastSeat));
    }
    /* Keep the proposal separately. Nothing is saved to disk here. */
    generateSeatingPlan();
    previewSession = *currentSession;
    previewLastCount = database.lastCount;
    if (previewLastCount)
    {
        previewLast = malloc((size_t)previewLastCount * sizeof(LastSeat));
    }
    if (previewLastCount && previewLast)
    {
        memcpy(previewLast, database.last, (size_t)previewLastCount * sizeof(LastSeat));
    }
    /* Restore the live session and its previous-seat history. */
    *currentSession = *original;
    database.lastCount = oldCount;
    if (oldCount)
    {
        memcpy(database.last, old, (size_t)oldCount * sizeof(LastSeat));
    }
    free(original);
    free(old);
    rebuildSearchIndexesAndGraph();
    if (previewLastCount && !previewLast)
    {
        clearPreview();
        setError("Not enough memory for preview.");
        return 0;
    }
    previewValid = 1;
    previewActive = database.active;
    return 1;
}
static int getFormIndex(const char *key, int count)
{
    return parseInteger(getFormValue(key), count);
}
static int uniqueVenue(const char *name, int skip)
{
    for (int i = 0; i < currentSession->venueCount; i++)
    {
        if (i != skip && !strcmp(currentSession->venues[i].name, name))
        {
            return 0;
        }
    }
    return 1;
}
static int uniqueHall(const char *name, int v, int skip)
{
    for (int i = 0; i < currentSession->hallCount; i++)
    {
        if (i != skip && currentSession->halls[i].venue == v &&
            !strcmp(currentSession->halls[i].name, name))
        {
            return 0;
        }
    }
    return 1;
}
/* ---------- CSV import ---------- */
#define CSV_COLUMNS 32
#define CSV_FIELD 256
#define CSV_LIMIT (2 * 1024 * 1024)
/* Remove spaces and line endings from both ends of a CSV field. */
static void trim(char *v)
{
    size_t n = strlen(v), a = 0;
    while (a < n && isspace((unsigned char)v[a]))
    {
        a++;
    }
    while (n > a && isspace((unsigned char)v[n - 1]))
    {
        n--;
    }
    memmove(v, v + a, n - a);
    v[n - a] = 0;
}
/* Read one CSV row, including quoted commas and escaped quotes. */
static int readCsvRecord(const char **cursor, const char *end,
                         char out[CSV_COLUMNS][CSV_FIELD])
{
    const char *p = *cursor;
    int count = 0;
    if (p >= end)
    {
        return 0;
    }
    for (;;)
    {
        if (count >= CSV_COLUMNS)
        {
            return -1;
        }
        char *v = out[count++];
        int n = 0;
        if (p < end && *p == '"')
        {
            p++;
            int closed = 0;
            while (p < end)
            {
                char c = *p++;
                if (c == '"')
                {
                    if (p < end && *p == '"')
                    {
                        p++;
                        c = '"';
                    }
                    else
                    {
                        closed = 1;
                        break;
                    }
                }
                if (n >= CSV_FIELD - 1)
                {
                    return -1;
                }
                v[n++] = c;
            }
            if (!closed)
            {
                return -1;
            }
            while (p < end && (*p == ' ' || *p == '\t'))
            {
                p++;
            }
            if (p < end && *p != ',' && *p != '\r' && *p != '\n')
            {
                return -1;
            }
        }
        else
        {
            while (p < end && *p != ',' && *p != '\r' && *p != '\n')
            {
                if (*p == '"' || n >= CSV_FIELD - 1)
                {
                    return -1;
                }
                v[n++] = *p++;
            }
        }
        v[n] = 0;
        trim(v);
        if (p == end)
        {
            *cursor = p;
            return count;
        }
        if (*p == ',')
        {
            p++;
            continue;
        }
        if (*p == '\r')
        {
            p++;
        }
        if (p < end && *p == '\n')
        {
            p++;
        }
        *cursor = p;
        return count;
    }
}
static void normalizeHeader(char *v)
{
    int k = 0;
    for (int i = 0; v[i]; i++)
    {
        if (isalnum((unsigned char)v[i]))
        {
            v[k++] = (char)tolower((unsigned char)v[i]);
        }
    }
    v[k] = 0;
}
/* Validate all rows first. Add students only if the entire file is valid. */
static void importStudentsFromCsv(const char *p, size_t size)
{
    char row[CSV_COLUMNS][CSV_FIELD];
    const char *end = p + size;
    int record = 1;
    if (memchr(p, 0, size))
    {
        setError("CSV contains a null byte. Save it as UTF-8 CSV.");
        return;
    }
    if (size >= 3 && (unsigned char)p[0] == 0xef && (unsigned char)p[1] == 0xbb &&
        (unsigned char)p[2] == 0xbf)
    {
        p += 3;
    }
    /* Find the three required columns. Their order can vary. */
    int n = readCsvRecord(&p, end, row), u = -1, na = -1, d = -1;
    if (n <= 0)
    {
        setError("CSV is empty or its header is invalid.");
        return;
    }
    int columns = n;
    for (int i = 0; i < n; i++)
    {
        normalizeHeader(row[i]);
        if (!strcmp(row[i], "usn") || !strcmp(row[i], "roll") || !strcmp(row[i], "usnroll") ||
            !strcmp(row[i], "rollnumber") || !strcmp(row[i], "usnnumber"))
        {
            if (u >= 0)
            {
                setError("CSV has multiple USN / roll columns.");
                return;
            }
            u = i;
        }
        else if (!strcmp(row[i], "name") || !strcmp(row[i], "studentname"))
        {
            if (na >= 0)
            {
                setError("CSV has multiple Name columns.");
                return;
            }
            na = i;
        }
        else if (!strcmp(row[i], "department") || !strcmp(row[i], "dept"))
        {
            if (d >= 0)
            {
                setError("CSV has multiple Department columns.");
                return;
            }
            d = i;
        }
    }
    if (u < 0 || na < 0 || d < 0)
    {
        setError("Required CSV headers are USN / roll, Name and Department.");
        return;
    }
    /* Keep new students here until every row has passed validation. */
    Student *pending = calloc(MAX_STUDENTS, sizeof(Student));
    if (!pending)
    {
        setError("Not enough memory for import.");
        return;
    }
    int added = 0, skipped = 0;
    while (p < end)
    {
        record++;
        n = readCsvRecord(&p, end, row);
        if (n == 1 && !row[0][0])
        {
            continue;
        }
        if (n < 0 || n != columns)
        {
            snprintf(errorText, sizeof(errorText),
                     "CSV record %d has invalid quoting or a different column count.", record);
            goto done;
        }
        char *id = row[u], *name = row[na], *dept = row[d];
        makeUppercase(id);
        if (!*id || strlen(id) >= 48 || !*name || strlen(name) >= 80 || !*dept ||
            strlen(dept) >= 64)
        {
            snprintf(errorText, sizeof(errorText),
                     "CSV record %d has missing or overly long student fields.", record);
            goto done;
        }
        for (char *q = id; *q; q++)
        {
            if (!isalnum((unsigned char)*q) && *q != '-' && *q != '_')
            {
                snprintf(errorText, sizeof(errorText),
                         "CSV record %d has an invalid USN / roll.", record);
                goto done;
            }
        }
        int duplicate = findStudentByUsn(id) >= 0;
        for (int i = 0; i < added && !duplicate; i++)
        {
            if (!strcmp(pending[i].usn, id))
            {
                duplicate = 1;
            }
        }
        if (duplicate)
        {
            skipped++;
            continue;
        }
        if (currentSession->studentCount + added >= MAX_STUDENTS)
        {
            setError("Import would exceed the student limit. No records were imported.");
            goto done;
        }
        Student *v = &pending[added++];
        copyText(v->usn, 48, id);
        copyText(v->name, 80, name);
        copyText(v->department, 64, dept);
        v->hall = v->seat = v->lastHall = v->lastSeat = -1;
    }
    /* Only now add the validated students to the real session. */
    for (int i = 0; i < added; i++)
    {
        currentSession->students[currentSession->studentCount] = pending[i];
        addToWaitingQueue(&currentSession->students[currentSession->studentCount]);
        currentSession->studentCount++;
    }
    importAdded = added;
    importSkipped = skipped;
    addHistoryEvent("CSV import: %d added, %d duplicates skipped", added, skipped);
    rebuildSearchIndexesAndGraph();
    saveDatabase();
done:
    free(pending);
}

/* ---------- Website actions ---------- */
/* Add a venue or change its name. */
static void handleVenue(void)
{
    const char *name = getFormValue("name");

    int i = *getFormValue("id") ? getFormIndex("id", currentSession->venueCount)
                                : currentSession->venueCount;
    if (i < 0 || i >= MAX_VENUES || !*name || strlen(name) >= 64 || !uniqueVenue(name, i))
    {
        setError("Enter a unique venue name within the available capacity.");
        return;
    }
    if (i == currentSession->venueCount)
    {
        currentSession->venueCount++;
    }
    copyText(currentSession->venues[i].name, 64, name);
    addHistoryEvent("Venue saved: %s", name);
}

/* Remove a venue only when it has no halls. */
static void handleDeleteVenue(void)
{

    int i = getFormIndex("id", currentSession->venueCount);
    if (i < 0)
    {
        setError("Venue not found.");
        return;
    }
    for (int h = 0; h < currentSession->hallCount; h++)
    {
        if (currentSession->halls[h].venue == i)
        {
            setError("Remove or move the venue's halls first.");
            return;
        }
    }
    memmove(&currentSession->venues[i], &currentSession->venues[i + 1],
            (currentSession->venueCount - i - 1) * sizeof(Venue));
    currentSession->venueCount--;
    for (int h = 0; h < currentSession->hallCount; h++)
    {
        if (currentSession->halls[h].venue > i)
        {
            currentSession->halls[h].venue--;
        }
    }
    addHistoryEvent("Venue removed");
}

/* Add or edit a hall and update its seat layout. */
static void handleHall(void)
{
    const char *name = getFormValue("name");

    int i = *getFormValue("id") ? getFormIndex("id", currentSession->hallCount)
                                : currentSession->hallCount,
        v = getFormIndex("venue", currentSession->venueCount),
        r = parsePositiveInteger(getFormValue("rows")),
        c = parsePositiveInteger(getFormValue("cols"));
    if (i < 0 || i >= MAX_HALLS || v < 0 || r < 0 || c < 0 || r > MAX_SEATS_PER_HALL / c ||
        !*name || strlen(name) >= 64 || !uniqueHall(name, v, i))
    {
        setError("Check hall name, venue and dimensions. A hall may contain up to 512 seats.");
        return;
    }
    if (i == currentSession->hallCount)
    {
        memset(&currentSession->halls[i], 0, sizeof(Hall));
        currentSession->hallCount++;
    }
    Hall *h = &currentSession->halls[i];
    if (h->rows && (h->rows != r || h->cols != c))
    {
        for (int j = 0; j < currentSession->studentCount; j++)
        {
            Student *p = &currentSession->students[j];
            if (p->hall == i)
            {
                addToWaitingQueue(p);
            }
            if (p->lastHall == i)
            {
                p->lastHall = p->lastSeat = -1;
            }
        }
        memset(h->blocked, 0, MAX_SEATS_PER_HALL);
        addHistoryEvent("Hall resized; affected students moved to queue");
    }
    h->venue = v;
    h->rows = r;
    h->cols = c;
    copyText(h->name, 64, name);
    addHistoryEvent("Hall saved: %s", name);
    allocateWaitingStudents();
}

/* Remove a hall and return affected students to the queue. */
static void handleDeleteHall(void)
{

    int i = getFormIndex("id", currentSession->hallCount);
    if (i < 0)
    {
        setError("Hall not found.");
        return;
    }
    removeHallAssignments(i);
    memmove(&currentSession->halls[i], &currentSession->halls[i + 1],
            (currentSession->hallCount - i - 1) * sizeof(Hall));
    currentSession->hallCount--;
    addHistoryEvent("Hall removed");
    allocateWaitingStudents();
}

/* Register a student or edit an existing student. */
static void handleStudent(void)
{
    const char *name = getFormValue("name");

    int i = *getFormValue("id") ? getFormIndex("id", currentSession->studentCount)
                                : currentSession->studentCount;
    char usn[256];
    copyText(usn, sizeof(usn), getFormValue("usn"));
    makeUppercase(usn);
    int found = findStudentByUsn(usn);
    if (i < 0 || i >= MAX_STUDENTS || !*name || strlen(name) >= 80 || !*usn ||
        strlen(usn) >= 48 || (found >= 0 && found != i) ||
        strlen(getFormValue("department")) >= 64)
    {
        setError("Check student details and unique USN.");
        return;
    }
    for (char *p = usn; *p; p++)
    {
        if (!isalnum((unsigned char)*p) && *p != '-' && *p != '_')
        {
            setError("USN may contain letters, numbers, hyphens and underscores.");
            return;
        }
    }
    Student *p = &currentSession->students[i];
    int changed = i < currentSession->studentCount && strcmp(p->usn, usn) != 0;
    if (i == currentSession->studentCount)
    {
        memset(p, 0, sizeof(*p));
        p->hall = p->seat = p->lastHall = p->lastSeat = -1;
        currentSession->studentCount++;
        addToWaitingQueue(p);
    }
    else if (strcmp(p->usn, usn))
    {
        for (int k = 0; k < currentSession->pairCount; k++)
        {
            if (!strcmp(currentSession->pairs[k].a, p->usn))
            {
                copyText(currentSession->pairs[k].a, 48, usn);
            }
            if (!strcmp(currentSession->pairs[k].b, p->usn))
            {
                copyText(currentSession->pairs[k].b, 48, usn);
            }
        }
    }
    copyText(p->usn, 48, usn);
    copyText(p->name, 80, name);
    copyText(p->department, 64, getFormValue("department"));
    addHistoryEvent("Student saved: %s", usn);
    if (changed)
    {
        resolveSeatingConflicts();
    }
    /* Registration joins the queue. Allocation is explicit. */
}

/* Remove a student and any restricted pairs using that USN. */
static void handleDeleteStudent(void)
{

    int i = getFormIndex("id", currentSession->studentCount);
    if (i < 0)
    {
        setError("Student not found.");
        return;
    }
    char id[48];
    copyText(id, 48, currentSession->students[i].usn);
    for (int k = 0; k < currentSession->pairCount;)
    {
        if (!strcmp(currentSession->pairs[k].a, id) || !strcmp(currentSession->pairs[k].b, id))
        {
            memmove(&currentSession->pairs[k], &currentSession->pairs[k + 1],
                    (currentSession->pairCount - k - 1) * sizeof(Pair));
            currentSession->pairCount--;
        }
        else
        {
            k++;
        }
    }
    memmove(&currentSession->students[i], &currentSession->students[i + 1],
            (currentSession->studentCount - i - 1) * sizeof(Student));
    currentSession->studentCount--;
    addHistoryEvent("Student removed: %s", id);
    rebuildSearchIndexesAndGraph();
    allocateWaitingStudents();
}

/* Generate a new seating plan. */
static void handleAllocate(void)
{

    if (!currentSession->hallCount || !currentSession->studentCount)
    {
        setError("Add students and halls first.");
        return;
    }
    generateSeatingPlan();
}

/* Try to seat students who are still waiting. */
static void handleQueue(void)
{

    int n = allocateWaitingStudents();
    addHistoryEvent("Waiting queue processed: %d allocated", n);
}

/* Update attendance and offer a released seat to the queue. */
static void handleAttendance(void)
{

    int i = getFormIndex("id", currentSession->studentCount);
    if (i < 0)
    {
        setError("Student not found.");
        return;
    }
    Student *p = &currentSession->students[i];
    int absent = !strcmp(getFormValue("absent"), "1");
    if (absent && !p->absent)
    {
        p->absent = 1;
        p->hall = p->seat = -1;
        p->queue = 0;
        int n = allocateWaitingStudents();
        addHistoryEvent("%s absent; %d waiting students allocated", p->usn, n);
    }
    else if (!absent && p->absent)
    {
        p->absent = 0;
        addToWaitingQueue(p);
        int n = allocateWaitingStudents();
        addHistoryEvent("%s present; %d waiting students allocated", p->usn, n);
    }
}

/* Block or unblock one seat. */
static void handleBlock(void)
{

    int h = getFormIndex("hall", currentSession->hallCount);
    if (h < 0)
    {
        setError("Hall not found.");
        return;
    }
    int c = parseInteger(getFormValue("seat"),
                         currentSession->halls[h].rows * currentSession->halls[h].cols);
    if (c < 0)
    {
        setError("Seat not found.");
        return;
    }
    Hall *p = &currentSession->halls[h];
    p->blocked[c] = !p->blocked[c];
    int i = findSeatOccupant(h, c);
    if (p->blocked[c] && i >= 0)
    {
        addToWaitingQueue(&currentSession->students[i]);
    }
    addHistoryEvent("Seat %s: %s", p->name, p->blocked[c] ? "blocked" : "unblocked");
    allocateWaitingStudents();
}

/* Add a pair of students who must not sit next to each other. */
static void handlePair(void)
{

    char x[48], y[48];
    if (strlen(getFormValue("a")) >= 48 || strlen(getFormValue("b")) >= 48)
    {
        setError("USN too long.");
        return;
    }
    copyText(x, 48, getFormValue("a"));
    copyText(y, 48, getFormValue("b"));
    makeUppercase(x);
    makeUppercase(y);
    if (currentSession->pairCount >= MAX_PAIRS || findStudentByUsn(x) < 0 ||
        findStudentByUsn(y) < 0 || !strcmp(x, y))
    {
        setError("Choose two different registered students.");
        return;
    }
    for (int k = 0; k < currentSession->pairCount; k++)
    {
        if ((!strcmp(x, currentSession->pairs[k].a) &&
             !strcmp(y, currentSession->pairs[k].b)) ||
            (!strcmp(y, currentSession->pairs[k].a) && !strcmp(x, currentSession->pairs[k].b)))
        {
            setError("Pair already exists.");
            return;
        }
    }
    copyText(currentSession->pairs[currentSession->pairCount].a, 48, x);
    copyText(currentSession->pairs[currentSession->pairCount].b, 48, y);
    currentSession->pairCount++;
    addHistoryEvent("Restricted pair added");
    resolveSeatingConflicts();
}

/* Remove a restricted pair. */
static void handleDeletePair(void)
{

    int i = getFormIndex("id", currentSession->pairCount);
    if (i < 0)
    {
        setError("Pair not found.");
        return;
    }
    memmove(&currentSession->pairs[i], &currentSession->pairs[i + 1],
            (currentSession->pairCount - i - 1) * sizeof(Pair));
    currentSession->pairCount--;
    addHistoryEvent("Restricted pair removed");
}

/* Save the allocation settings. */
static void handleOptions(void)
{

    currentSession->balance = !strcmp(getFormValue("balance"), "1");
    addHistoryEvent("Allocation settings saved");
}

/* Create a separate examination session. */
static void handleSession(void)
{
    const char *name = getFormValue("name");

    if (database.count >= MAX_SESSIONS || !*name || strlen(name) >= 80)
    {
        setError("Enter a session name. Up to 24 sessions can be stored.");
        return;
    }
    database.active = database.count++;
    currentSession = &database.sessions[database.active];
    initializeSession(currentSession, name);
    addHistoryEvent("Session created");
}

/* Open a previously saved session. */
static void handleSwitch(void)
{

    int i = parseInteger(getFormValue("id"), database.count);
    if (i < 0)
    {
        setError("Session not found.");
        return;
    }
    database.active = i;
    currentSession = &database.sessions[i];
}

/* ---------- Route browser actions to the matching function ---------- */
/* Read the requested action and call the matching operation below. */
static void handleAction(void)
{
    const char *a = getFormValue("action");
    if (!strcmp(a, "lookup"))
    {
        char id[256];
        copyText(id, sizeof(id), getFormValue("usn"));
        makeUppercase(id);
        int hash = findStudentByUsn(id), binary = findStudentWithBinarySearch(id);
        lookupIndex = hash == binary ? hash : -1;
        return;
    }
    if (!strcmp(a, "preview"))
    {
        createPreview();
        return;
    }
    if (!strcmp(a, "discardPreview"))
    {
        clearPreview();
        return;
    }
    if (!strcmp(a, "applyPreview"))
    {
        if (!previewValid || previewActive != database.active)
        {
            setError("This preview is no longer available. Generate a new preview.");
            return;
        }
        *currentSession = previewSession;
        database.lastCount = previewLastCount;
        if (previewLastCount)
        {
            memcpy(database.last, previewLast, (size_t)previewLastCount * sizeof(LastSeat));
        }
        clearPreview();
        addHistoryEvent("Seating preview applied");
        rebuildSearchIndexesAndGraph();
        saveDatabase();
        return;
    }
    clearPreview();
    if (!strcmp(a, "demo"))
    {
        if (currentSession->venueCount || currentSession->hallCount ||
            currentSession->studentCount)
        {
            setError("Example data can only be loaded into an empty session.");
            return;
        }
        currentSession->venueCount = 2;
        copyText(currentSession->venues[0].name, 64, "North venue");
        copyText(currentSession->venues[1].name, 64, "South venue");
        currentSession->hallCount = 2;
        for (int h = 0; h < 2; h++)
        {
            Hall *a = &currentSession->halls[h];
            a->venue = h;
            copyText(a->name, 64, "Main hall");
            a->rows = 3;
            a->cols = 4;
        }
        for (int i = 0; i < 16; i++)
        {
            Student *p = &currentSession->students[i];
            memset(p, 0, sizeof(*p));
            snprintf(p->usn, 48, "DEMO%03d", i + 1);
            snprintf(p->name, 80, "Sample student %03d", i + 1);
            copyText(p->department, 64, "Example");
            p->hall = p->seat = p->lastHall = p->lastSeat = -1;
            currentSession->studentCount++;
            addToWaitingQueue(p);
        }
        addHistoryEvent("Example data loaded");
        rebuildSearchIndexesAndGraph();
        generateSeatingPlan();
        rebuildSearchIndexesAndGraph();
        saveDatabase();
        return;
    }
    if (!strcmp(a, "venue"))
    {
        handleVenue();
    }
    else if (!strcmp(a, "deleteVenue"))
    {
        handleDeleteVenue();
    }
    else if (!strcmp(a, "hall"))
    {
        handleHall();
    }
    else if (!strcmp(a, "deleteHall"))
    {
        handleDeleteHall();
    }
    else if (!strcmp(a, "student"))
    {
        handleStudent();
    }
    else if (!strcmp(a, "deleteStudent"))
    {
        handleDeleteStudent();
    }
    else if (!strcmp(a, "allocate"))
    {
        handleAllocate();
    }
    else if (!strcmp(a, "queue"))
    {
        handleQueue();
    }
    else if (!strcmp(a, "attendance"))
    {
        handleAttendance();
    }
    else if (!strcmp(a, "block"))
    {
        handleBlock();
    }
    else if (!strcmp(a, "pair"))
    {
        handlePair();
    }
    else if (!strcmp(a, "deletePair"))
    {
        handleDeletePair();
    }
    else if (!strcmp(a, "options"))
    {
        handleOptions();
    }
    else if (!strcmp(a, "session"))
    {
        handleSession();
    }
    else if (!strcmp(a, "switch"))
    {
        handleSwitch();
    }
    else
    {
        setError("Unknown action.");
        return;
    }
    if (!errorText[0])
    {
        rebuildSearchIndexesAndGraph();
        saveDatabase();
    }
}
/* ---------- JSON responses ---------- */
static char *buf;
static size_t len, capacity;
/* Add formatted text to the growing JSON response buffer. */
static void appendJsonText(const char *fmt, ...)
{
    for (;;)
    {
        if (capacity - len < 256)
        {
            capacity = capacity ? capacity * 2 : 8192;
            char *p = realloc(buf, capacity);
            if (!p)
            {
                fprintf(stderr, "Out of memory\n");
                exit(1);
            }
            buf = p;
        }
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(buf + len, capacity - len, fmt, ap);
        va_end(ap);
        if (n < 0)
        {
            exit(1);
        }
        if ((size_t)n < capacity - len)
        {
            len += (size_t)n;
            return;
        }
        capacity = (len + (size_t)n + 1) * 2;
        char *p = realloc(buf, capacity);
        if (!p)
        {
            exit(1);
        }
        buf = p;
    }
}
/* Add a quoted JSON string, escaping characters when needed. */
static void appendJsonString(const char *v)
{
    appendJsonText("\"");
    for (const unsigned char *p = (const unsigned char *)v; *p; p++)
    {
        if (*p == '"' || *p == '\\')
        {
            appendJsonText("\\%c", *p);
        }
        else if (*p < 32)
        {
            appendJsonText("\\u%04x", *p);
        }
        else
        {
            appendJsonText("%c", *p);
        }
    }
    appendJsonText("\"");
}
/* Build the data sent to the browser, including any temporary preview. */
static void buildStateJson(void)
{
    /* JSON is the text format the browser uses to display the current state. */
    len = 0;
    appendJsonText("{\"error\":");
    appendJsonString(errorText);
    appendJsonText(
        ",\"lookupIndex\":%d,\"importAdded\":%d,\"importSkipped\":%d,\"active\":%d,\"name\":",
        lookupIndex, importAdded, importSkipped, database.active);
    appendJsonString(currentSession->name);
    appendJsonText(",\"balance\":%d,\"consecutive\":%d,\"diagonal\":%d,\"sessions\":[",
                   currentSession->balance, currentSession->consecutive,
                   currentSession->diagonal);
    for (int i = 0; i < database.count; i++)
    {
        if (i)
        {
            appendJsonText(",");
        }
        appendJsonString(database.sessions[i].name);
    }
    /* Send venues and halls, followed by students, pairs and history. */
    appendJsonText("],\"venues\":[");
    for (int i = 0; i < currentSession->venueCount; i++)
    {
        if (i)
        {
            appendJsonText(",");
        }
        appendJsonString(currentSession->venues[i].name);
    }
    appendJsonText("],\"halls\":[");
    for (int h = 0; h < currentSession->hallCount; h++)
    {
        Hall *a = &currentSession->halls[h];
        if (h)
        {
            appendJsonText(",");
        }
        appendJsonText("{\"name\":");
        appendJsonString(a->name);
        appendJsonText(",\"venue\":%d,\"rows\":%d,\"cols\":%d,\"cells\":[", a->venue, a->rows,
                       a->cols);
        for (int c = 0; c < a->rows * a->cols; c++)
        {
            if (c)
            {
                appendJsonText(",");
            }
            appendJsonText("%d", a->blocked[c] ? -2 : findSeatOccupant(h, c));
        }
        appendJsonText("]}");
    }
    appendJsonText("],\"students\":[");
    for (int i = 0; i < currentSession->studentCount; i++)
    {
        Student *p = &currentSession->students[i];
        if (i)
        {
            appendJsonText(",");
        }
        appendJsonText("{\"usn\":");
        appendJsonString(p->usn);
        appendJsonText(",\"name\":");
        appendJsonString(p->name);
        appendJsonText(",\"department\":");
        appendJsonString(p->department);
        appendJsonText(",\"hall\":%d,\"seat\":%d,\"absent\":%d,\"queue\":%llu}", p->hall,
                       p->seat, p->absent, p->queue);
    }
    appendJsonText("],\"pairs\":[");
    for (int i = 0; i < currentSession->pairCount; i++)
    {
        if (i)
        {
            appendJsonText(",");
        }
        appendJsonText("[");
        appendJsonString(currentSession->pairs[i].a);
        appendJsonText(",");
        appendJsonString(currentSession->pairs[i].b);
        appendJsonText("]");
    }
    appendJsonText("],\"events\":[");
    for (int i = currentSession->eventCount - 1; i >= 0; i = currentSession->events[i].prev)
    {
        if (i != currentSession->eventCount - 1)
        {
            appendJsonText(",");
        }
        appendJsonText("{\"time\":");
        appendJsonString(currentSession->events[i].time);
        appendJsonText(",\"message\":");
        appendJsonString(currentSession->events[i].message);
        appendJsonText("}");
    }
    /* A preview is sent separately from the committed student records. */
    appendJsonText("],\"preview\":");
    if (!previewValid)
    {
        appendJsonText("null");
    }
    else
    {
        appendJsonText("[");
        for (int i = 0; i < previewSession.studentCount; i++)
        {
            Student *p = &previewSession.students[i];
            if (i)
            {
                appendJsonText(",");
            }
            appendJsonText("{\"hall\":%d,\"seat\":%d,\"queue\":%llu}", p->hall, p->seat,
                           p->queue);
        }
        appendJsonText("]");
    }
    appendJsonText("}");
}
/* ---------- Local HTTP server ---------- */
/* Keep sending until the complete response has been written. */
static void sendCompleteResponse(SOCKET c, const char *p, size_t n)
{
    while (n)
    {
        int k = send(c, p, (int)(n > 65536 ? 65536 : n), 0);
        if (k <= 0)
        {
            return;
        }
        p += k;
        n -= k;
    }
}
/* Send an HTTP status, headers and response body. */
static void sendHttpResponse(SOCKET c, const char *status, const char *type, const char *p,
                             size_t n)
{
    char head[256];
    int k = snprintf(head, sizeof(head),
                     "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %llu\r\nConnection: "
                     "close\r\nCache-Control: no-store\r\n\r\n",
                     status, type, (unsigned long long)n);
    sendCompleteResponse(c, head, k);
    sendCompleteResponse(c, p, n);
}
/* Send a website file such as HTML, CSS or JavaScript. */
static void serveStaticFile(SOCKET c, const char *path)
{
    const char *file = NULL, *type = NULL;
    if (!strcmp(path, "/") || !strcmp(path, "/index.html"))
    {
        file = "index.html";
        type = "text/html; charset=utf-8";
    }
    else if (!strcmp(path, "/app.js"))
    {
        file = "app.js";
        type = "text/javascript; charset=utf-8";
    }
    else if (!strcmp(path, "/style.css"))
    {
        file = "style.css";
        type = "text/css; charset=utf-8";
    }
    else if (!strcmp(path, "/print.css"))
    {
        file = "print.css";
        type = "text/css; charset=utf-8";
    }
    else if (!strcmp(path, "/students-template.csv"))
    {
        file = "students-template.csv";
        type = "text/csv; charset=utf-8";
    }
    if (!file)
    {
        sendHttpResponse(c, "404 Not Found", "text/plain", "Not found", 9);
        return;
    }
    FILE *f = fopen(file, "rb");
    if (!f)
    {
        sendHttpResponse(c, "404 Not Found", "text/plain", "File missing", 12);
        return;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    char *p = malloc(n ? n : 1);
    if (!p)
    {
        fclose(f);
        return;
    }
    size_t got = fread(p, 1, n, f);
    fclose(f);
    sendHttpResponse(c, "200 OK", type, p, got);
    free(p);
}
/* Read one browser request and route it to the correct operation. */
static void handleHttpRequest(SOCKET c)
{
    /* A browser can send a request in several pieces. Read until the
       headers and the number of body bytes stated in Content-Length arrive. */
    size_t max = CSV_LIMIT + 32768;
    char *req = malloc(max + 1);
    if (!req)
    {
        return;
    }
    int used = 0, bodyAt = -1, length = 0;
    while ((size_t)used < max)
    {
        int n = recv(c, req + used, (int)(max - used), 0);
        if (n <= 0)
        {
            goto done;
        }
        used += n;
        req[used] = 0;
        if (bodyAt < 0)
        {
            char *p = strstr(req, "\r\n\r\n");
            if (p)
            {
                bodyAt = (int)(p - req) + 4;
                if (bodyAt > 32768)
                {
                    goto done;
                }
                char *l = strstr(req, "Content-Length:");
                if (!l)
                {
                    l = strstr(req, "content-length:");
                }
                if (l && l < p)
                {
                    long v = strtol(strchr(l, ':') + 1, NULL, 10);
                    if (v < 0 || v > CSV_LIMIT)
                    {
                        sendHttpResponse(c, "413 Payload Too Large", "text/plain",
                                         "Upload too large", 16);
                        goto done;
                    }
                    length = (int)v;
                }
            }
            else if (used > 32768)
            {
                goto done;
            }
        }
        if (bodyAt >= 0 && used >= bodyAt + length)
        {
            break;
        }
    }
    if (bodyAt < 0 || used < bodyAt + length)
    {
        goto done;
    }
    /* The method is GET or POST. The path tells us which page or action to use. */
    char method[12], path[256];
    if (sscanf(req, "%11s %255s", method, path) != 2)
    {
        goto done;
    }
    if (!strcmp(path, "/api") || !strcmp(path, "/import"))
    {
        errorText[0] = 0;
        lookupIndex = -1;
        importAdded = importSkipped = 0;
        if (!strcmp(path, "/import"))
        {
            if (strcmp(method, "POST"))
            {
                sendHttpResponse(c, "405 Method Not Allowed", "text/plain",
                                 "Method not allowed", 18);
                goto done;
            }
            clearPreview();
            importStudentsFromCsv(req + bodyAt, (size_t)length);
        }
        else if (!strcmp(method, "POST"))
        {
            if (length > 16000)
            {
                sendHttpResponse(c, "413 Payload Too Large", "text/plain", "Request too large",
                                 17);
                goto done;
            }
            req[bodyAt + length] = 0;
            parseFormData(req + bodyAt);
            handleAction();
        }
        else if (strcmp(method, "GET"))
        {
            sendHttpResponse(c, "405 Method Not Allowed", "text/plain", "Method not allowed",
                             18);
            goto done;
        }
        buildStateJson();
        sendHttpResponse(c, "200 OK", "application/json; charset=utf-8", buf, len);
    }
    else if (!strcmp(method, "GET"))
    {
        serveStaticFile(c, path);
    }
    else
    {
        sendHttpResponse(c, "404 Not Found", "text/plain", "Not found", 9);
    }
done:
    free(req);
}
/* Start the server, load saved data and handle browser requests one at a time. */
int main(int argc, char **argv)
{
    int port = argc > 1 ? atoi(argv[1]) : 8080;
    if (port < 1 || port > 65535)
    {
        return 1;
    }
#ifdef _WIN32
    WSADATA ws;
    if (WSAStartup(MAKEWORD(2, 2), &ws))
    {
        return 1;
    }
#endif
    loadDatabase();
    rebuildSearchIndexesAndGraph();
    randomState = (uint32_t)time(NULL) ^ (uint32_t)(uintptr_t)&database;
    if (!randomState)
    {
        randomState = 12345;
    }
    SOCKET server = socket(AF_INET, SOCK_STREAM, 0);
    if (server == INVALID_SOCKET)
    {
        fprintf(stderr, "Cannot create server\n");
        return 1;
    }
    int yes = 1;
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof(yes));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((unsigned short)port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(server, (struct sockaddr *)&addr, sizeof(addr)) || listen(server, 16))
    {
        fprintf(stderr, "Cannot listen on port %d\n", port);
        closesocket(server);
        return 1;
    }
    printf("ExamHall running at http://localhost:%d\n", port);
    fflush(stdout);
    for (;;)
    {
        SOCKET c = accept(server, NULL, NULL);
        if (c == INVALID_SOCKET)
        {
            continue;
        }
/* Browsers may open a connection before sending a request. */
#ifdef _WIN32
        DWORD timeout = 2000;
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
#else
        struct timeval timeout = {2, 0};
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
#endif
        handleHttpRequest(c);
        closesocket(c);
    }
}