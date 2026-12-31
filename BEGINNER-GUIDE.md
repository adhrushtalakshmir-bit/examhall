# ExamHall C backend walkthrough

Start with `backend.c`. It contains both the seating logic and the local web server. The seating functions use the same C records that the website displays.

## 1. The records

| Record | What it stores |
| --- | --- |
| `Venue` | A venue name |
| `Hall` | Its venue index, rows, columns and blocked seats |
| `Student` | USN, name, department, current seat, previous seat and attendance |
| `Pair` | Two USNs that must not sit next to one another |
| `Event` | A time, message and index of the previous history event |
| `Session` | The arrays and settings for one examination |
| `LastSeat` | The most recent venue, hall, row and column for a USN |
| `Database` | All sessions and the last-seat records |

C arrays start at index 0. The website displays rows and seats starting at 1. A student with `hall = -1` has no assigned hall. A nonzero `queue` value records the student's place in the waiting order.

## 2. Follow one allocation

1. `generateSeatingPlan` remembers the previous seats, clears current assignments for present students and shuffles their order.
2. `addToWaitingQueue` gives each student a queue number.
3. `allocateWaitingStudents` sorts the waiting indexes by queue number and tries each student.
4. `tryAssignStudent` calls `findAvailableSeat`. That function tries halls and seats in a shuffled order.
5. `isSeatAllowed` checks blocked seats, occupancy, the student's previous seat and neighbouring students.
6. `hasConflictingNeighbor` compares row and column distances. It consults the conflict graph for consecutive USNs and restricted pairs.
7. `assignSeat` records a successful assignment and removes the student from the queue. If no seat fits, the student stays waiting.
8. During a full allocation, `tryRelocateStudent` may try moving one already seated student. If it cannot find a valid move, it restores that student's seat.

For example, in a hall with three columns, seats R1-S1 and R1-S2 are neighbours. R1-S1 and R1-S3 are not. The default rules also check diagonal neighbours.

## 3. Data structures and algorithms

- **Arrays** hold students, halls and seats. A seat index becomes a row with division and a column with the remainder.
- **Hash table** in `findStudentByUsn` uses `hashUsn`, `buckets` and `chain` to find a USN. The chain stores student indexes.
- **Merge sort** in `mergeSortStudentIndexes` sorts a separate array of student indexes by USN.
- **Binary search** in `findStudentWithBinarySearch` repeatedly halves that sorted range.
- **Conflict graph** in `buildGraph` marks pairs that cannot sit next to each other. The two-dimensional `graph` array stores these relationships.
- **Waiting queue** uses increasing queue numbers. `allocateWaitingStudents` tries older requests first.
- **History list** uses each event's `prev` index to link to the previous event.
- **Greedy allocation** tries the first valid seat found. **Limited backtracking** tries relocating one student when direct placement fails.

`rebuildSearchIndexesAndGraph` refreshes the search structures and graph after records change.

## 4. Attendance, CSV and previews

- `handleAttendance` releases an absent student's seat, then calls `allocateWaitingStudents`. Marking a student present again puts them in the queue.
- `importStudentsFromCsv` reads the header and validates rows. It holds new records in a temporary array until the whole file is valid. Duplicate USNs are skipped.
- `createPreview` copies the current session and last-seat history, generates a proposal, then restores the original state. Applying the preview saves the proposal. Discarding it frees the temporary copy.
- `handleHall`, `handleStudent`, `handleBlock` and the other `handle...` functions each deal with one website action.

## 5. How the website connects

Start at `main` at the bottom of the file. It loads the saved database and waits for a local browser request. `handleHttpRequest` reads the request. `parseFormData` and `getFormValue` read form fields, and `handleAction` chooses the matching operation. `buildStateJson` prepares the response for the browser.

`saveDatabase` writes `exam-data.bin`. `loadDatabase` reads it on startup. The structure layout and file version are unchanged by this refactor.

## 6. Build and explain

Stop the server, run `build.cmd` with a supported C compiler installed, then run `run.cmd`. The ZIP also includes a compiled Windows executable.

For a demonstration, register a few students, add a hall, preview the plan, apply it, then mark one student absent. Follow the functions in section 2 while explaining the result.
