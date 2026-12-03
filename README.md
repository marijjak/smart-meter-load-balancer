# Smart Meter Load Balancer

A service that collects smart meter readings and spreads them across **N Worker processes** using the rule `meter id % N`.
When a Worker leaves, its meters move to the remaining Workers; when it comes back, they move home again, and a query for a meter always returns its complete, correct history.

![C++](https://img.shields.io/badge/C%2B%2B-20-blue)
![Windows](https://img.shields.io/badge/platform-Windows-0078D6)
![WinSock2](https://img.shields.io/badge/network-WinSock2-informational)
![No STL](https://img.shields.io/badge/STL-not%20used-success)

> Industrial Communication Protocols (IKP), Faculty of Technical Sciences, Novi Sad — project 2 (2026/27): *Load Balancing by meter number*.

## Contents

- [How it works](#how-it-works)
- [Architecture](#architecture)
- [Protocol](#protocol)
- [Data structures](#data-structures)
- [Code layout](#code-layout)
- [Building](#building)
- [Running](#running)
- [Tests](#tests)
- [Status](#status)
- [Team](#team)

## How it works

The system has three kinds of processes:

| Process | Role | Start with |
| --- | --- | --- |
| **User (UR)** | sends writes (meter, time, kWh) and history queries for one meter, prints the replies | `User.exe` |
| **Load Balancer (LB)** | accepts users on port **5059** and Workers on port **5060**, keeps the `meter → Worker` map and forwards requests | `LoadBalancer.exe <N>` |
| **Worker (WR)** | stores all readings of its meters and answers writes and queries | `Worker.exe <id>` (0 … N−1) |

Life of a single write:

1. The User sends `WRITE` with its own `requestId`.
2. The LB gives it a unique `lbId`, remembers who asked, and puts the request into the central queue **Q**.
3. The LB finds the meter's owner (home Worker = `meter % N`, or the current owner if the meter has been moved) and puts the request into that Worker's send queue.
4. The Worker stores the reading and replies with `ACK`; the LB looks up the user by `lbId`, restores the original `requestId` and sends the confirmation back.

No LB thread ever waits for a Worker: requests and replies travel through queues, so many Workers can work at the same time.

## Architecture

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

### Threads

Thread names come from the Serbian names used in the code.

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

The number of LB threads depends only on N, not on the number of users.

## Protocol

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

| Message | Direction | Body |
| --- | --- | --- |
| `WRITE` | UR → LB → WR | one `Reading` |
| `QUERY` | UR → LB → WR | meter number |
| `ACK` | WR → LB → UR | status (0 = OK) |
| `QUERY_RESP` | WR → LB → UR | meter number, reading count, array of (time, kWh) |
| `ERROR` | LB → UR, LB → WR | error code |
| `REGISTER` / `REGISTER_OK` | WR ↔ LB | Worker id / empty |
| `LEAVE_BEGIN` / `LEAVE_OK` | WR ↔ LB | empty (leave request / permission to shut down) |
| `RECLAIM` | LB → WR | list of meters to hand over, or `FLAG_ALL` = all of them |
| `TRANSFER` | WR → LB → WR | up to 512 readings per packet |
| `TRANSFER_END` | WR → LB, LB → WR | total number of readings sent (for checking) |

Full definitions are in [`NetLib/Common.h`](NetLib/Common.h).

## Data structures

All data structures are written from scratch, without the STL, in the `DSLib` static library, and each has its own tests in `DSTests`.

| Structure | Used for | Notes |
| --- | --- | --- |
| **Hash map** (chaining, `uint32` key) | LB: meter → owner; LB: `lbId` → pending request; WR: meter → readings; UR: `requestId` → request | hash `key × 2654435761`, doubles above 75% load, can be walked in chunks of 256 buckets |
| **Dynamic array** | WR: readings of one meter; LB: session list in TCIT | elements are contiguous, so the whole array is sent as the `QUERY_RESP` body |
| **Growable ring buffer** (critical section + semaphore) | LB: queue Q, each Worker's send queue, reply queue, TSEOBA job queue; WR: input queue | producer/consumer, `rbPop` wakes up on `stopEvent` |
| **Linked FIFO list** | LB: parking for requests to meters that are being moved | one node per request, no upper limit; requests leave in arrival order, so writes to the same meter never get reordered |

## Code layout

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

The two halves of the LB meet only through [`LoadBalancer/Dogovor.h`](LoadBalancer/Dogovor.h) ("agreement"): `workerAttach`, `meterRoute`, `workerEnqueue` (Worker side) and `pendingComplete`, `pendingSetWorker`, `pendingFailWorker` (user side). It also states the lock order: the meter map is always locked before the pending map, never the other way round.

## Building

1. Open `SmartMeterLB.slnx` in Visual Studio 2026 (the projects use the `v145` toolset).
2. Pick platform **x64** and configuration **Debug** (for development) or **Release** (for measurements).
3. **Build → Build Solution.** Executables end up in `x64\Debug` or `x64\Release`.

## Running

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

### Console keys

| Process | Key | What it does |
| --- | --- | --- |
| LoadBalancer | `s` | status: users, requests, replies, bytes |
| LoadBalancer | `q` or Ctrl+C | clean shutdown; the Workers shut down after it |
| Worker | `q` | leave (`LEAVE_BEGIN`): its data is handed over to other Workers |
| Worker | `s` | number of meters and readings |
| Worker | Ctrl+C | shut down without leaving (data is lost; the LB treats it as a crash) |

## Tests

All results below come from the same machine (Windows, 8 logical cores), measured on 30 Nov 2026.

| Test | How to run | What it checks | Result |
| --- | --- | --- | --- |
| Data structures | `DSTests.exe` | dynamic array, hash map, ring buffer (4 producers and 4 consumers), FIFO list | 83 / 83 checks pass |
| NetLib | `NetTests.exe` | two processes exchange all 12 message types (15 cases, including a 1.2 MB reply) both ways; byte order; rejection of wrong lengths | pass |
| Functional test 1 | `pokreni.bat` (or `User.exe test1`) | writes and queries for meters 3, 13 and 27 | pass |
| Functional tests 2–4 | `funkcionalni.bat` | FT2: a query after Worker 3 leaves returns the same data; FT3: a write while Worker 3 is away, then it returns — old and new readings are both there; FT4: the last Worker is not allowed to leave | pass |
| Functional test 5 | `ft5.bat` | the LB is told to shut down while 4 users are sending; all 15 processes must end on their own | pass, 333 ms |
| Stress test 1 | `stress1.bat` (Release) | write throughput for N = 1, 2, 5, 10 with Performance Monitor counters | see below |
| Stress test 2 | `stress2.bat` (Release) | time to move Worker 3's meters away and back, with and without load; the fingerprint must not change | see below |
| Handles / UMDH | `umdh.bat` (Debug, admin) | handle counts and memory snapshots after start-up and after two identical rounds of writes | no leaks: handles stable, LB memory after round 2 is 436 bytes lower than after round 1 |

### Stress test 1 — write throughput

4 users at once, 10,000 writes (each to a different meter):

| N | Writes / s | Average latency (ms) | Worst 1% (ms) | LB threads |
| --- | --- | --- | --- | --- |
| 1 | 21,552 | 43.7 | 70.4 | 11 |
| 2 | 32,051 | 26.4 | 41.4 | 13 |
| 5 | 25,253 | 35.9 | 54.0 | 19 |
| 10 | 20,790 | 42.9 | 91.5 | 29 |

Throughput does not grow with N because the LB itself is the bottleneck (2.0–2.4 cores busy), while all Workers together use about one core, and the whole machine is 77–87% busy. The LB has 2N + 9 threads regardless of how many users connect.

### Stress test 2 — meter migration

N = 10, 10,000 meters × 10 readings. Phase A has no other traffic; in phase B two users send 100,000 writes each to other meters during the migration (some of those meters also live on Worker 3, so they move too):

| Phase | What is measured | Moved | Time | Longest meter-map hold in TSEOBA (chunk / finish) | Fingerprint |
| --- | --- | --- | --- | --- | --- |
| A | Worker 3 leaves (`LEAVE_BEGIN` → `LEAVE_OK`) | 1,000 meters, 10,000 readings | 2.8 ms | 0.048 / 0.081 ms | same |
| A | Worker 3 returns | 1,000 meters, 10,000 readings | 2.2 ms | 0.034 / 0.191 ms | same |
| B | Worker 3 leaves | 3,459 meters, 12,459 readings | 6.5 ms | 0.073 / 0.377 ms | same |
| B | Worker 3 returns | 8,868 meters, 33,868 readings | 18.4 ms | 0.128 / 1.673 ms | same |

The fingerprint of all 10,000 meters (100,000 readings, 249,950,000 Wh) is identical before and after every migration, so no reading is ever lost. Migration does not stall the LB: TSEOBA holds the meter map for at most 0.13 ms per chunk of 256 buckets. Users writing during phase B see no errors, about 10,300 writes per second each and about 24 ms average latency.

### Handles

| Process | After start-up | After round 1 | After round 2 |
| --- | --- | --- | --- |
| LoadBalancer | 151 | 173 | 172 |
| Worker 0 | 71 | 73 | 73 |
| User | 69 | 69 | — |

The second round (4 new connections, 50,000 writes) adds no handles, so nothing leaks; the growth in round 1 is one-time (Windows networking and thread-pool setup).

UMDH agrees: between round 1 and round 2 the LB's heap shrinks by 436 bytes (20,808 → 20,805 allocations), Worker 0 grows only by the new readings (+85 KB, fewer allocations), and the User keeps 14 extra allocations no matter how many requests it sent. Snapshots and diffs are in `rezultati\umdh_*.txt`.

## Status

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

## Team

| | Responsible for |
| --- | --- |
| **Marija** (Person 1) | User, user side of the LB, dynamic array, hash map, stress test 1 |
| **Gordana** (Person 2) | Worker, Worker side of the LB and migration, ring buffer, FIFO list, stress test 2 |
| Together | protocol, NetLib, shutdown and memory-leak tests, documentation |
