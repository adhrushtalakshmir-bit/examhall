# ExamHall

For a step-by-step explanation of the C code, open [BEGINNER-GUIDE.md](BEGINNER-GUIDE.md).

An examination seat management website with a C backend and a responsive HTML, CSS and JavaScript interface. All seating decisions, validation, searches and persistence run in C. The browser renders the returned state and sends user actions.

## Run on Windows

1. Keep the project files together.
2. Double-click `run.cmd`. Open http://localhost:8080 if the browser does not open automatically.
3. Add venues and halls under **Venue & halls**, then register students and choose **Allocate seats**. The empty dashboard also offers example data.
4. Keep the server window open while using the site. Press Ctrl+C to stop it.

## Import students from CSV

Open **Students**, select **Import CSV**, and choose a UTF-8 CSV file. The dialog includes a downloadable template. Use the headers `USN / roll,Name,Department` in any order. Common USN and department header variants are also accepted. Quoted fields, commas inside quotes, Windows line endings and UTF-8 BOMs are supported.

The **Download template** button on the Students screen and in the import dialog creates the CSV directly in your browser. The bundled `students-template.csv` can also be opened from the project folder.

Files may be up to 2 MB. Duplicate USNs are skipped, including duplicates within the file. Invalid rows or an exceeded student limit cancel the entire import and show an error. Imported students join the waiting queue. Run allocation when ready.

## Preview and print

Under **Allocate seats**, choose **Preview seating plan** to generate a temporary proposal. Review hall assignments, then apply or discard it. Current assignments and saved data remain unchanged until you apply the proposal. Editing the session invalidates the preview.

Open **Seating charts**, choose a hall or all halls, and select **Print / Save PDF**. Charts use the current committed assignments. Your browser provides the printer and PDF options.

## Edit and rebuild

Edit `backend.c`, stop the running server, run `build.cmd` with GCC, Clang, Zig or the Visual Studio C compiler available, and run `run.cmd` again. Visual Studio users should run the build from a Developer Command Prompt. The included Windows executable can be used without a compiler. Changes to HTML, CSS and JavaScript take effect on refresh.

## Allocation rules

- A new allocation randomizes candidate ordering and excludes the most recent seat for each USN, including across saved sessions.
- Consecutive numeric suffixes with the same USN prefix and explicitly restricted pairs cannot sit next to each other. Neighbour checks include diagonals within the same hall.
- Hall balancing is optional. A bounded one-person relocation search is attempted during a full allocation when direct placement fails.
- If no eligible seat is found, the student remains in the waiting queue. A different seat cannot always be guaranteed when capacity or constraints prevent it.
- Marking a seated student absent releases the seat and processes waiting students in FIFO order. Existing seated students are left in place during queue processing. Marking a student present again places them in the queue for a different eligible seat.
- Changing hall dimensions releases its assignments, clears its blocked-seat flags and processes the queue. Blocking a seat releases its occupant and processes the queue.
- Adding a restricted pair or changing a USN resolves existing neighbouring conflicts through the queue. Removing a restriction makes more seats eligible for future allocations.

## Data and limits

The server writes `exam-data.bin` in the project directory and keeps a previous copy as `exam-data.bak` on Windows. Back up the data file before changing the C data structures or replacing the executable. The binary format is versioned and intended for the same build family. The server is intended for local use and listens on the loopback address.

Layouts are added and edited in the interface. The source defines resource ceilings of 64 venues, 128 halls, 512 seats per hall, 2,048 students per session and 24 saved sessions. These are implementation limits, not required layout sizes.

## Structure

- `backend.c` — C web server, seating algorithm, storage, attendance, hash lookup, merge sort, binary search and conflict graph.
- `index.html`, `style.css`, `app.js` — browser interface.
- `build.cmd`, `run.cmd` — Windows build and launch shortcuts.
