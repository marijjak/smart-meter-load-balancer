<div align="center">

# ⚡ Smart Meter Load Balancer

**A multi-process, multi-threaded C++ service that collects smart-meter readings
and spreads them across N Worker processes — and keeps every reading safe while
Workers leave and come back.**

![C++](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)
![Windows](https://img.shields.io/badge/platform-Windows-0078D6?logo=windows&logoColor=white)
![Visual Studio](https://img.shields.io/badge/Visual%20Studio-2026-5C2D91?logo=visualstudio&logoColor=white)
![WinSock2](https://img.shields.io/badge/network-WinSock2%20%2F%20TCP-informational)
![No STL](https://img.shields.io/badge/STL-not%20used-success)
![Tests](https://img.shields.io/badge/tests-all%20passing-brightgreen)
![Leaks](https://img.shields.io/badge/memory%20%26%20handle%20leaks-none-brightgreen)

*Industrial Communication Protocols (IKP) · Faculty of Technical Sciences, Novi Sad · Project 2 (2026/27) — "Load Balancing by meter number"*

[How it works](#-how-it-works) ·
[Architecture](#%EF%B8%8F-architecture) ·
[Migration](#-worker-leaving-and-returning) ·
[Protocol](#-protocol) ·
[Build & run](#-building) ·
[Results](#-test-results) ·
[Design decisions](#-design-decisions)

</div>

---

## 📊 At a glance

<table>
<tr>
<td align="center"><h3>32,051</h3>writes / second<br><sub>peak, 4 users, N = 2</sub></td>
<td align="center"><h3>2.8 ms</h3>to move 1,000 meters<br><sub>10,000 readings, Worker leaving</sub></td>
<td align="center"><h3>0</h3>readings lost<br><sub>in every migration test</sub></td>
<td align="center"><h3>0</h3>leaks<br><sub>handles and heap (UMDH)</sub></td>
</tr>
<tr>
<td align="center"><h3>2N + 9</h3>LB threads<br><sub>no matter how many users</sub></td>
<td align="center"><h3>1,024</h3>users per LB<br><sub>one <code>select</code> loop</sub></td>
<td align="center"><h3>83 / 83</h3>data-structure checks<br><sub>DSTests</sub></td>
<td align="center"><h3>5 / 5</h3>functional tests<br><sub>FT1 – FT5</sub></td>
</tr>
</table>

## ✨ Highlights

- 🧭 **Deterministic routing** — every meter has a *home* Worker: `meter id % N`.
- 🔄 **Live migration** — when a Worker leaves, its meters (and all their history) move to the least-loaded Workers; when it comes back, they move home again. Users don't notice anything except a few milliseconds of extra latency.
- 🅿️ **Parking instead of blocking** — requests for a meter that is being moved wait in a FIFO "parking lot" and follow the data, so writes to one meter are never reordered and never lost.
- 🚦 **No LB thread ever waits for a Worker** — everything travels through queues, so ten Workers really work at the same time.
- 🧱 **Everything from scratch** — hash map, dynamic array, growable ring buffer and linked FIFO list are our own code (no STL), each with its own tests.
- 🧪 **Fully scripted tests** — functional, stress, shutdown, handle and UMDH tests run from `.bat` files and leave their results in `rezultati\`.
- 🛑 **Clean shutdown** — `q` on the Load Balancer stops 15 processes in about a third of a second, with nothing left running.

---

## 🧩 How it works

The system has three kinds of processes:

| | Process | Role | Start with |
| --- | --- | --- | --- |
| 👤 | **User (UR)** | sends writes (meter, time, kWh) and history queries for one meter, prints the replies | `User.exe` |
| ⚖️ | **Load Balancer (LB)** | accepts users on port **5059** and Workers on port **5060**, keeps the `meter → Worker` map and forwards requests | `LoadBalancer.exe <N>` |
| 🗄️ | **Worker (WR)** | stores all readings of its meters and answers writes and queries | `Worker.exe <id>` (0 … N−1) |

Think of the LB as a post-office sorting room: letters (requests) come in through one door, get a tracking number, are dropped into the right mailbag (a Worker's send queue) and leave through another door. Replies come back the same way and are matched to the sender by the tracking number.

### 📨 Life of a single write

```mermaid
sequenceDiagram
    autonumber
    participant U as User
    participant C as TCIT (read)
    participant Q as queue Q
    participant R as TRAS (route)
    participant S as TSL k (send)
    participant W as Worker k
    participant P as TPR k (receive)
    participant O as TODG (reply)

    U->>C: WRITE (requestId = 17)
    C->>C: new lbId = 9001, remember (user, 17)
    C->>Q: push
    Q->>R: pop
    R->>R: meterRoute: owner of the meter = k
    R->>S: workerEnqueue(k)
    S->>W: WRITE (lbId 9001)
    W->>W: store the reading
    W->>P: ACK (lbId 9001)
    P->>P: pendingComplete(9001) gives (user, 17)
    P->>O: reply queue
    O->>U: ACK (requestId = 17)
```

1. The User sends `WRITE` with its own `requestId`.
2. The LB gives it a unique `lbId`, remembers who asked, and puts the request into the central queue **Q**.
3. The LB finds the meter's owner (home Worker = `meter % N`, or the current owner if the meter has been moved) and puts the request into that Worker's send queue.
4. The Worker stores the reading and replies with `ACK`; the LB looks up the user by `lbId`, restores the original `requestId` and sends the confirmation back.

A query works exactly the same way; the reply is `QUERY_RESP` with the full history of the meter.

---

## 🏗️ Architecture

```mermaid
flowchart LR
    subgraph UR["User x n"]
        UM["main thread: menu and sending"]
        TPO["TPO: receives replies"]
    end

    subgraph LB["Load Balancer"]
        TPRIH["TPRIH: accepts on 5059 and 5060"]
        TCIT["TCIT: reads requests"]
        Q[("queue Q")]
        TRAS["TRAS: meterRoute"]
        PEND[("pending requests: lbId -> user")]
        TSL["TSL x N: sending"]
        TPR["TPR x N: receiving"]
        RO[("reply queue")]
        TODG["TODG: sends replies"]
        TSEOBA["TSEOBA: meter migration"]
    end

    subgraph WR["Worker x N"]
        TPRIJ["TPRIJ: receiving"]
        IN[("input queue")]
        TOBR["TOBR: processing"]
    end

    UM -->|"WRITE / QUERY"| TCIT
    TPRIH -.->|"new session"| TCIT
    TCIT --> PEND
    TCIT --> Q
    Q --> TRAS
    TRAS --> TSL
    TSL -->|"port 5060"| TPRIJ
    TPRIJ --> IN
    IN --> TOBR
    TOBR -->|"ACK / QUERY_RESP"| TPR
    TPR -->|"pendingComplete"| PEND
    PEND --> RO
    RO --> TODG
    TODG --> TPO
    TPR -.->|"LEAVE_BEGIN / TRANSFER"| TSEOBA
```

### 🧵 Threads

Thread names come from the Serbian names used in the code (see the [glossary](#-glossary)).

| Process | Thread | Count | Job |
| --- | --- | --- | --- |
| LB | main | 1 | console (`s` = status, `q` = shut down), starts and stops all other threads |
| LB | TPRIH (accept) | 1 | `select` over both listening sockets; a user becomes a new session, a Worker goes to `workerAttach` after `REGISTER` |
| LB | TCIT (read) | 1 | `select` over all users (`FD_SETSIZE` = 1024), new `lbId`, entry in the pending map, push to Q |
| LB | TRAS (route) | 1 | takes requests from Q and sends them on through `meterRoute` |
| LB | TSL (send) | N | the only thread that sends to one Worker |
| LB | TPR (receive) | N | the only thread that receives from one Worker |
| LB | TSEOBA (migrate) | 1 | moves meters when a Worker leaves or comes back |
| LB | TODG (reply) | 1 | the only thread that sends to users |
| WR | main, TPRIJ, TOBR | 3 | console and leaving; receiving; processing |
| UR | main, TPO | 2 | menu and sending (window of 256 requests); receiving and printing |

The LB therefore has **2N + 6** threads of its own, plus 3 that Windows adds to every networked process (thread pool) — **2N + 9** in Task Manager. The number depends only on N, never on the number of users.

### 🔐 Who owns what

Every socket has exactly **one** reader thread and **one** writer thread, so no two threads ever write to the same socket and messages never interleave.

| Shared thing | Protected by | Touched by |
| --- | --- | --- |
| Queue Q, Worker send queues, reply queue, TSEOBA queue | critical section + semaphore inside the ring buffer | producer / consumer pairs |
| Meter map (`meter → owner, state`) and parking | one critical section | TRAS, TSEOBA, TPR (Worker crash) |
| Pending map (`lbId → user, requestId`) | one critical section | TCIT, TPR, TSEOBA |
| User session | reference count (`InterlockedIncrement` / `Decrement`) | TCIT, TODG, TPR — freed by whoever drops the last reference |

**Lock order:** the meter map is always locked *before* the pending map, never the other way round — that single rule makes a deadlock between the two impossible. It is written down in [`Dogovor.h`](LoadBalancer/Dogovor.h).

---

## 🔄 Worker leaving and returning

This is the heart of the project: a Worker can say "I'm leaving" (`q` in its window) and the system keeps going with all of its data intact.

### Meter states

```mermaid
stateDiagram-v2
    direction LR
    [*] --> HOME : first request
    HOME --> MOVING : home Worker leaves
    MOVING --> BORROWED : data arrived at the new owner
    BORROWED --> RETURNING : home Worker is back
    RETURNING --> HOME : data arrived back home
    BORROWED --> MOVING : the borrower leaves too
    HOME --> [*] : owner crashed (data lost)
    BORROWED --> [*] : owner crashed (data lost)
```

While a meter is `MOVING` or `RETURNING`, new requests for it go to the **parking** (a FIFO list). When the move is finished they are released, in arrival order, to the new owner — right behind the data.

### Leaving

```mermaid
sequenceDiagram
    autonumber
    participant K as Worker k (leaving)
    participant T as TSEOBA
    participant M as meter map
    participant A as other Workers

    K->>T: LEAVE_BEGIN
    alt k is the last active Worker
        T-->>K: ERROR (LAST_WORKER), k keeps working
    else other Workers are active
        loop 256 buckets at a time
            T->>M: mark k's meters MOVING, pick the least-loaded target
        end
        T->>K: RECLAIM (FLAG_ALL)
        loop up to 512 readings per packet
            K->>T: TRANSFER
            T->>A: TRANSFER (sorted by new owner)
        end
        K->>T: TRANSFER_END (total count)
        T->>A: TRANSFER_END (count, for checking)
        T->>M: meters become BORROWED, parking is released
        T->>K: LEAVE_OK
        K->>K: shuts down
    end
```

`RECLAIM` is queued behind all requests already sent to Worker k, so k finishes them before it packs up its data.

### Returning

When Worker k starts again with the same id, it registers, and TSEOBA:

1. marks every meter whose home is k but which lives elsewhere as `RETURNING` (again 256 buckets at a time),
2. sends each current owner a `RECLAIM` with the list of *its* borrowed meters,
3. forwards every `TRANSFER` packet unchanged to Worker k until all owners have sent `TRANSFER_END`,
4. sends Worker k a `TRANSFER_END` with the total, switches the meters back to `HOME` and releases the parking.

> [!TIP]
> TSEOBA holds the meter map only for one chunk of 256 buckets at a time (at most 0.13 ms in our tests), so normal routing keeps running *during* a migration.

### What if a Worker crashes?

If a Worker disappears without `LEAVE_BEGIN` (window closed, Ctrl+C), the LB treats it as a crash: its meters are removed from the map (their data is gone with the process), every request that was waiting on it gets `ERROR (WORKER_FAILED)`, and the next request for one of those meters picks a new owner.

---

## 📡 Protocol

Every message has a 12-byte header followed by a body of `length` bytes. All numbers travel in network byte order; `float` and `int64` are converted with NetLib helpers (`floatToNet`, `i64ToNet`).

```c
typedef struct {
    uint16_t type;       // message type
    uint16_t flags;      // FLAG_ALL with RECLAIM
    uint32_t requestId;  // pairs a request with its reply
    uint32_t length;     // body length in bytes
} MsgHeader;             // 12 bytes

typedef struct {
    uint32_t meterId;    // meter number
    int64_t  timestamp;  // Unix seconds
    float    kwh;        // consumption
} Reading;               // 16 bytes
```

| # | Message | Direction | Body |
| --- | --- | --- | --- |
| 1 | `WRITE` | UR → LB → WR | one `Reading` |
| 2 | `QUERY` | UR → LB → WR | meter number |
| 3 | `ACK` | WR → LB → UR | status (0 = OK) |
| 4 | `QUERY_RESP` | WR → LB → UR | meter number, reading count, array of (time, kWh) |
| 5 | `ERROR` | LB → UR, LB → WR | error code |
| 6 / 7 | `REGISTER` / `REGISTER_OK` | WR ↔ LB | Worker id / empty |
| 8 / 12 | `LEAVE_BEGIN` / `LEAVE_OK` | WR ↔ LB | empty (leave request / permission to shut down) |
| 9 | `TRANSFER` | WR → LB → WR | up to 512 readings per packet |
| 10 | `TRANSFER_END` | WR → LB, LB → WR | total number of readings sent (for checking) |
| 11 | `RECLAIM` | LB → WR | list of meters to hand over, or `FLAG_ALL` = all of them |

### Error codes

| Code | Name | When |
| --- | --- | --- |
| 1 | `ERR_NO_WORKERS` | a user request arrives and no Worker is active |
| 2 | `ERR_WORKER_FAILED` | the Worker holding the request crashed |
| 3 | `ERR_LAST_WORKER` | the last active Worker tried to leave — it is told to keep working |
| 4 | `ERR_BAD_REQUEST` | malformed message (wrong length, unknown type) |

### Limits

| Constant | Value | Meaning |
| --- | --- | --- |
| `LB_USER_PORT` | 5059 | users connect here |
| `LB_WORKER_PORT` | 5060 | Workers connect here |
| `MAX_WORKERS` | 32 | largest allowed N |
| `USER_WINDOW` | 256 | requests one user may have "in flight" |
| `TRANSFER_BATCH` | 512 | readings per `TRANSFER` packet |
| `MAX_BODY_SIZE` | 16 MB | anything bigger is a protocol error |

Full definitions are in [`NetLib/Common.h`](NetLib/Common.h).

---

## 🧱 Data structures

All data structures are written from scratch, without the STL, in the `DSLib` static library, and each has its own tests in `DSTests`.

| Structure | Used for | Notes |
| --- | --- | --- |
| 🗂️ **Hash map** (chaining, `uint32` key) | LB: meter → owner; LB: `lbId` → pending request; WR: meter → readings; UR: `requestId` → request | hash `key × 2654435761`, doubles above 75% load, can be walked in chunks of 256 buckets |
| 📏 **Dynamic array** | WR: readings of one meter; LB: session list in TCIT | elements are contiguous, so the whole array is sent as the `QUERY_RESP` body |
| 🔁 **Growable ring buffer** (critical section + semaphore) | LB: queue Q, each Worker's send queue, reply queue, TSEOBA job queue; WR: input queue | producer/consumer, `rbPop` wakes up on `stopEvent` |
| 🔗 **Linked FIFO list** | LB: parking for requests to meters that are being moved | one node per request, no upper limit; requests leave in arrival order, so writes to the same meter never get reordered |

---

## 📁 Code layout

```
SmartMeterLB.slnx
├── NetLib/          static lib: WinSock setup, recvAll/sendAll, whole-message send/receive, Common.h (protocol)
├── DSLib/           static lib: DynArray, HashMap, RingBuffer, FifoList
├── LoadBalancer/
│   ├── LoadBalancer.cpp     main thread, startup and shutdown
│   ├── Dogovor.h            the only calls between the two halves of the LB (signatures + rules)
│   ├── Users.*  Pending.*   user side: TPRIH, TCIT, TRAS, TODG, sessions, pending requests
│   ├── Workers.* MeterMap.* Worker side: worker table, TSL/TPR, meter map and parking
│   └── Migration.*          TSEOBA: moves meters when a Worker leaves or returns
├── Worker/          Worker.exe and its storage (Storage)
├── User/            User.exe: menu, test1, stress, fingerprint; Client = connection and TPO thread
├── DSTests/         data structure tests
├── NetTests/        NetLib test: two processes exchange every message type
├── pokreni.bat      starts the whole system
├── funkcionalni.bat functional tests 2, 3 and 4 (leave, return, last Worker)
├── ft5.bat          functional test 5 (shutting everything down mid-load)
├── stress1.bat      stress test 1 for N = 1, 2, 5, 10
├── stress2.bat      stress test 2: migration and return time with 10,000 meters
└── umdh.bat         UMDH snapshots and handle counts (needs admin)
```

The two halves of the LB meet only through [`LoadBalancer/Dogovor.h`](LoadBalancer/Dogovor.h) ("agreement"):

| Side | Function | What it does |
| --- | --- | --- |
| Worker side | `workerAttach` | a Worker passed `REGISTER`: start its TSL and TPR |
| Worker side | `meterRoute` | find (or pick) the owner of a meter and queue the request — or park it |
| Worker side | `workerEnqueue` | put a message into one Worker's send queue |
| User side | `pendingComplete` | a reply arrived: find the user by `lbId` and queue the reply |
| User side | `pendingSetWorker` | remember which Worker holds a request |
| User side | `pendingFailWorker` | a Worker crashed: answer all its requests with `ERROR` |

---

## 🔨 Building

1. Open `SmartMeterLB.slnx` in **Visual Studio 2026** (the projects use the `v145` toolset).
2. Pick platform **x64** and configuration **Debug** (for development) or **Release** (for measurements).
3. **Build → Build Solution.** Executables end up in `x64\Debug` or `x64\Release`.

> [!NOTE]
> No external libraries are needed — only the Windows SDK (`ws2_32.lib`).

## ▶️ Running

### Quickest

Double-click `pokreni.bat`: it starts the LB with N = 10, ten Workers and one User that runs functional test 1. From the command line:

```bat
pokreni.bat                    :: N = 10, functional test 1
pokreni.bat 5                  :: N = 5
pokreni.bat 10 meni            :: User opens the menu
pokreni.bat 10 stress 0 10000  :: 10,000 writes
```

### By hand

Each process in its own window, in this order:

```bat
x64\Debug\LoadBalancer.exe 10
x64\Debug\Worker.exe 0
x64\Debug\Worker.exe 1
...
x64\Debug\User.exe
```

### 🎬 Try a migration yourself

1. `pokreni.bat 10 meni` — the system starts with a User menu.
2. In the User window write a few readings for meter **13** (`1`), then query it (`2`). Meter 13 lives on Worker 3 (13 % 10 = 3).
3. In the window of **Worker 3** press `q` — it hands its meters over and closes.
4. Query meter 13 again: the same history, now served by another Worker.
5. Start `x64\Debug\Worker.exe 3` again and query once more — meter 13 is back home, history unchanged.

### User modes

| Command | What it does |
| --- | --- |
| `User.exe` | menu: `1` write, `2` query, `0` exit |
| `User.exe test1` | functional test 1: 10 writes for meters 3, 13 and 27, then a query for each and a check |
| `User.exe stress <first> <count> [perMeter]` | writes for meters `first … first+count−1`; measures writes per second and latency (average, worst 1%) |
| `User.exe otisak <first> <count> [file]` | "fingerprint": reading count and total Wh per meter plus a checksum; two fingerprints are compared before and after a migration |

### Options for automated tests

| Command | What it does |
| --- | --- |
| `Worker.exe <id> -v` | also prints every write and query |
| `Worker.exe <id> -odjava <file>` | leaves (same as `q`) as soon as `<file>` appears |
| `LoadBalancer.exe <N> -stop <file>` | shuts down cleanly (same as `q`) as soon as `<file>` appears |
| `User.exe <mode> ... -pauza <name>` | waits for file `<name>1` before its work and `<name>2` after it, so UMDH can take snapshots |

### ⌨️ Console keys

| Process | Key | What it does |
| --- | --- | --- |
| LoadBalancer | `s` | status: users, requests, replies, bytes |
| LoadBalancer | `q` or Ctrl+C | clean shutdown; the Workers shut down after it |
| Worker | `q` | leave (`LEAVE_BEGIN`): its data is handed over to other Workers |
| Worker | `s` | number of meters and readings |
| Worker | Ctrl+C | shut down without leaving (data is lost; the LB treats it as a crash) |

---

## 🧪 Test results

All results below come from the same machine (Windows, 8 logical cores), measured on 30 Nov 2026.

| | Test | How to run | What it checks | Result |
| --- | --- | --- | --- | --- |
| ✅ | Data structures | `DSTests.exe` | dynamic array, hash map, ring buffer (4 producers and 4 consumers), FIFO list | 83 / 83 checks pass |
| ✅ | NetLib | `NetTests.exe` | two processes exchange all 12 message types (15 cases, including a 1.2 MB reply) both ways; byte order; rejection of wrong lengths | pass |
| ✅ | Functional test 1 | `pokreni.bat` (or `User.exe test1`) | writes and queries for meters 3, 13 and 27 | pass |
| ✅ | Functional test 2 | `funkcionalni.bat` | a query after Worker 3 leaves returns the same data | pass |
| ✅ | Functional test 3 | `funkcionalni.bat` | a write while Worker 3 is away, then it returns — old and new readings are both there | pass |
| ✅ | Functional test 4 | `funkcionalni.bat` | the last Worker is not allowed to leave | pass |
| ✅ | Functional test 5 | `ft5.bat` | the LB is told to shut down while 4 users are sending; all 15 processes must end on their own | pass, 333 ms |
| ✅ | Stress test 1 | `stress1.bat` (Release) | write throughput for N = 1, 2, 5, 10 with Performance Monitor counters | see below |
| ✅ | Stress test 2 | `stress2.bat` (Release) | time to move Worker 3's meters away and back, with and without load; the fingerprint must not change | see below |
| ✅ | Handles / UMDH | `umdh.bat` (Debug, admin) | handle counts and memory snapshots after start-up and after two identical rounds of writes | no leaks |

### 🚀 Stress test 1 — write throughput

**Phase A:** 4 users at once, 10,000 writes in total (each to a different meter).
**Phase B:** 4 users × 50,000 writes (200,000 in total) while `typeperf` records CPU, memory, threads, handles, context switches and TCP every second.

```mermaid
xychart-beta
    title "Writes per second (4 users)"
    x-axis "Number of Workers (N)" [1, 2, 5, 10]
    y-axis "writes / s" 0 --> 35000
    bar [21552, 32051, 25253, 20790]
    line [26871, 21200, 19855, 17973]
```

<sub>Bars: phase A (10,000 writes). Line: phase B (200,000 writes, with counters recording).</sub>

| N | Phase A writes / s | Average latency (ms) | Worst 1% (ms) | Phase B writes / s | LB threads |
| --- | --- | --- | --- | --- | --- |
| 1 | 21,552 | 43.7 | 70.4 | 26,871 | 11 |
| 2 | **32,051** | 26.4 | 41.4 | 21,200 | 13 |
| 5 | 25,253 | 35.9 | 54.0 | 19,855 | 19 |
| 10 | 20,790 | 42.9 | 91.5 | 17,973 | 29 |

Every one of the 210,000 writes per N got its `ACK` — not a single `ERROR` reply in any run.

> [!IMPORTANT]
> **Why doesn't throughput grow with N?** On an 8-core machine the LB itself is the bottleneck: it keeps 2.0–2.4 cores busy moving bytes between sockets, while all Workers together use about one core, and the whole machine is 77–87% busy (the Users run on the same machine). More Workers only add threads that compete for the same cores. With Workers on separate machines their share would scale out.

### 🔄 Stress test 2 — meter migration

N = 10, 10,000 meters × 10 readings. Phase A has no other traffic; in phase B two users send 100,000 writes each to other meters during the migration (some of those meters also live on Worker 3, so they move too):

| Phase | What is measured | Moved | Time | Longest meter-map hold in TSEOBA (chunk / finish) | Fingerprint |
| --- | --- | --- | --- | --- | --- |
| A | Worker 3 leaves (`LEAVE_BEGIN` → `LEAVE_OK`) | 1,000 meters, 10,000 readings | **2.8 ms** | 0.048 / 0.081 ms | ✅ same |
| A | Worker 3 returns | 1,000 meters, 10,000 readings | **2.2 ms** | 0.034 / 0.191 ms | ✅ same |
| B | Worker 3 leaves | 3,459 meters, 12,459 readings | 6.5 ms | 0.073 / 0.377 ms | ✅ same |
| B | Worker 3 returns | 8,868 meters, 33,868 readings | 18.4 ms | 0.128 / 1.673 ms | ✅ same |

The fingerprint of all 10,000 meters (100,000 readings, 249,950,000 Wh) is identical before and after every migration, so no reading is ever lost. Migration does not stall the LB: TSEOBA holds the meter map for at most 0.13 ms per chunk of 256 buckets. Users writing during phase B see no errors, about 10,300 writes per second each and about 24 ms average latency.

### 🛑 Functional test 5 — shutdown under load

The LB gets `q` (through a trigger file) while 4 users are sending. It closes all sockets, its threads wake up from their queues, the Workers see the connection drop and exit, and the users report the lost connection and exit.

| Check | Result |
| --- | --- |
| LoadBalancer shut down cleanly | ✅ |
| Workers shut down cleanly | ✅ 10 / 10 |
| Users finished cleanly (interrupted mid-send) | ✅ 4 / 4 |
| Time from `q` until the last process ended | **333 ms** |
| Processes still running after 15 s | 0 |

### 🧹 Handles and memory

| Process | After start-up | After round 1 | After round 2 |
| --- | --- | --- | --- |
| LoadBalancer | 151 | 173 | 172 |
| Worker 0 | 71 | 73 | 73 |
| User | 69 | 69 | — |

The second round (4 new connections, 50,000 writes) adds no handles, so nothing leaks; the growth in round 1 is one-time (Windows networking and thread-pool setup).

UMDH agrees:

| Process | Change between round 1 and round 2 | Verdict |
| --- | --- | --- |
| LoadBalancer | −436 bytes (20,808 → 20,805 allocations) | ✅ no leak |
| Worker 0 | +85 KB with fewer allocations — the new readings it now stores | ✅ expected data |
| User | 14 extra allocations no matter how many requests it sent | ✅ one-time |

Snapshots and diffs are in `rezultati\umdh_*.txt`.

---

## 🧠 Design decisions

<details>
<summary><b>Why exactly one sending and one receiving thread per Worker (TSL / TPR)?</b></summary>
<br>

If two threads send on the same socket at once, their messages can get mixed up halfway. With exactly one sender per Worker no lock is needed around `send`, and a slow Worker only slows down its own queue — never the others.
</details>

<details>
<summary><b>Why does the LB replace the user's requestId with its own lbId?</b></summary>
<br>

Two users can both pick `requestId = 1`. The LB needs a number that is unique across all users so that a Worker's reply can be matched to the right user. The original `requestId` is kept in the pending map and put back before the reply goes out.
</details>

<details>
<summary><b>Why park requests instead of rejecting or blocking them?</b></summary>
<br>

Rejecting would make users retry and could reorder their writes. Blocking TRAS would stop routing for *all* meters while one Worker moves. Parking keeps everything else flowing and releases the waiting requests in order, right behind the data.
</details>

<details>
<summary><b>Why does TSEOBA work in chunks of 256 buckets?</b></summary>
<br>

Marking 10,000 meters under one lock would freeze routing for the whole time. Splitting the walk into chunks keeps every lock hold well under a millisecond; if the map grows between two chunks, the walk restarts and already-marked meters are skipped.
</details>

<details>
<summary><b>Why does a meter go to the least-loaded Worker instead of using meter % (N − 1)?</b></summary>
<br>

With `meter % (N − 1)` almost every meter in the system would change owner when one Worker leaves. Giving only the leaving Worker's meters to whoever has the fewest moves the minimum amount of data and keeps the load even.
</details>

<details>
<summary><b>Why a window of 256 requests per user?</b></summary>
<br>

One request at a time would leave the network idle while waiting for each reply. A window lets a user keep many requests in flight, which is what gives tens of thousands of writes per second, while still limiting how much memory one user can take up in the LB.
</details>

<details>
<summary><b>Why TCP_NODELAY?</b></summary>
<br>

Messages are small (a write is 28 bytes). Nagle's algorithm would hold them back waiting for more data and add noticeable delay. Where batching matters we do it ourselves (`TRANSFER` packets of 512 readings), so the LB switches Nagle off on every user and Worker connection.
</details>

---

## 🛠️ Troubleshooting

| You see | Cause | Fix |
| --- | --- | --- |
| `[LB] Ne mogu da otvorim port 5059 ili 5060 (da li je LB vec pokrenut?)` | another LB is still running, or the port is taken | close the old LB (`q`), or check with `netstat -ano \| findstr 5059` |
| `[WR k] Ne mogu da se povezem na LB … Da li je LB pokrenut?` | the LB is not running yet | start the LB first, then the Workers |
| `[UR] Ne mogu da se povezem na LB …` | the LB is not running | start the LB first |
| a write ends with `GRESKA` (no Workers) | no Worker has registered | start at least `Worker.exe 0` |
| a Worker's `q` is refused | it is the last active Worker | start another Worker first |
| `stress1.bat` says *Nema …\LoadBalancer.exe* | Release was not built | build **x64 / Release** |
| `umdh.bat` closes or skips UMDH | it needs admin rights and Debugging Tools for Windows | run it as administrator; install *Debugging Tools for Windows* (Windows SDK) |

---

## 📖 Glossary

The code and console messages are in Serbian. The most common names:

| Name | Serbian | Meaning |
| --- | --- | --- |
| TPRIH | *prihvat* | accepting connections |
| TCIT | *čitanje* | reading user requests |
| TRAS | *raspodela* | routing requests to Workers |
| TSL / TPR | *slanje / prijem* | sending to / receiving from one Worker |
| TODG | *odgovor* | sending replies to users |
| TSEOBA | *seoba* | migration of meters |
| TPRIJ / TOBR | *prijem / obrada* | Worker: receiving / processing |
| TPO | *prijem odgovora* | User: receiving replies |
| Dogovor | *dogovor* | agreement — the interface between the two halves of the LB |
| odjava / povratak | *odjava / povratak* | a Worker leaves / comes back |
| otisak | *otisak* | fingerprint — checksum of all meters, used to prove nothing was lost |
| brojilo | *brojilo* | smart meter |

---

## 🔭 Possible improvements

- 💾 **Persistence** — Workers keep data in memory only; writing to disk (or a copy on another Worker) would survive a crash.
- 🧮 **More LB threads where it hurts** — the LB is the bottleneck; splitting reading and routing over more threads (or using IOCP) would raise throughput on many-core machines.
- 🌐 **Multiple machines** — Workers on separate machines would remove the CPU competition seen in stress test 1.
- 📦 **Batching small writes** — packing several `WRITE`s into one TCP message would cut the per-message cost.

---

## ✅ Status

- [x] Protocol, NetLib and its test
- [x] Dynamic array, hash map, ring buffer, with tests
- [x] User: menu, 256-request window, test1, stress, fingerprint
- [x] LB: user intake, routing, pending requests, reply sending
- [x] LB: worker table, TSL/TPR, meter map, Worker crash without leaving
- [x] Worker: write, query, data hand-over, clean shutdown
- [x] Functional test 1, stress test 1
- [x] FIFO list, parking and meter migration (Worker leaving and returning)
- [x] Functional tests 2–5, stress test 2
- [x] Handle check and UMDH report
- [ ] Documentation and submission

## 👥 Team

| | Responsible for |
| --- | --- |
| **Marija** (Person 1) | User, user side of the LB, dynamic array, hash map, stress test 1 |
| **Gordana** (Person 2) | Worker, Worker side of the LB and migration, ring buffer, FIFO list, stress test 2 |
| Together | protocol, NetLib, shutdown and memory-leak tests, documentation |

<div align="center">
<br>
<sub>FTN Novi Sad · Industrial Communication Protocols · 2026/27</sub>
</div>
