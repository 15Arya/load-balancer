# Load Balancer and File Server in C++

A multithreaded TCP load balancer that shares requests between four file servers, checks their health, and stops using a server that goes down. Written in C++17 with POSIX sockets.

**Authors:** Gaurang Sant and Aryan Rana, IIT Delhi  
**Course:** Advanced Computer Networks (COL724/COL7524), Assignment 2  
**Report:** [PartB_report.pdf](PartB_report.pdf)

## The question

> When one server is slower than the others, how should a load balancer choose where to send each request?

## How it works

```
                          ┌──► server 0 (port 9001, slow: 1 thread)
client ──► load balancer ─┼──► server 1 (port 9002, 4 threads)
           (port 8000)    ├──► server 2 (port 9003, 4 threads)
                          └──► server 3 (port 9004, 4 threads)
```

- **Server:** stores and sends files. Requests wait in a queue until a worker thread is free.
- **Load balancer:** handles each client in its own thread, picks a healthy server, and passes the request and reply through.
- **Health checks:** one thread per server asks for its queue length every second. A server that does not answer is skipped until it answers again.
- **Clean shutdown:** on Ctrl+C, the load balancer finishes current requests and prints how many went to each server.

It can choose a server in two ways:

| Algorithm | Sends the request to | How fresh the information is |
|---|---|---|
| `least-queue` | The server with the shortest queue at the last health check | Up to about 1 second old |
| `least-conn` | The server with the fewest requests in progress | Always up to date |

## Results

We sent 1,000 requests from 8 client threads, with server 0 made slow on purpose. The counts include 5 uploads that set up the files.

| Server | `least-queue` | `least-conn` |
|---|---|---|
| 0 (slow) | 448 (44.6%) | 228 (22.7%) |
| 1 | 557 (55.4%) | 272 (27.1%) |
| 2 | 0 (0%) | 263 (26.2%) |
| 3 | 0 (0%) | 242 (24.1%) |

![Share of requests sent to each server](fig_distribution.png)

- **`least-conn` is clearly better here.** It shares the work almost evenly and cuts the slow server's load from 44.6% to 22.7%.
- **`least-queue` uses old information.** Between health checks it keeps sending everything to one server, so two servers got no work at all.

**When a server is killed:** the load balancer noticed after 494 ms, and used it again 484 ms after it restarted. In that first half second, 2,241 of 3,000 requests failed, because a dead server has no requests in progress and so looks like the best choice.

## Limits

- Failed requests are not retried on another server. Retrying, and marking a server as down on its first failed connection, would avoid most of the failures above.
- Each server keeps its own files, so a download can fail if the file was uploaded to a different server.
- If a file is uploaded while someone else is downloading it, the download can be cut short, because the server overwrites the file in place. The load test does both at once, so a few `connection lost during GET` messages are expected.
- Everything ran on one machine.

## Run it

You need Linux or macOS, `make`, and `g++` with C++17. The JSON library is included.

**1. Build**

```bash
git clone https://github.com/15Arya/load-balancer.git
cd load-balancer
make
```

**2. Create `config.json`** for the load balancer:

```bash
cat > config.json <<'EOF'
{
  "server": { "ip": "127.0.0.1", "port": 9000, "server_threads": 4, "client_threads": 8 },
  "load_balancer": {
    "ip": "127.0.0.1",
    "port": 8000,
    "health_interval_ms": 1000,
    "backends": [
      { "ip": "127.0.0.1", "port": 9001 },
      { "ip": "127.0.0.1", "port": 9002 },
      { "ip": "127.0.0.1", "port": 9003 },
      { "ip": "127.0.0.1", "port": 9004 }
    ]
  }
}
EOF
```

**3. Start the four servers**

```bash
bash start_backends.sh fcfs
```

**4. Start the load balancer** in a second terminal, in the same folder:

```bash
./lb --config config.json --algo least-conn --health-log my_health.log
```

Use `--algo least-queue` to try the other algorithm.

**5. Send requests** from a third terminal:

```bash
./client load ./workload --requests 1000 --config lb_config.json
```

**6. Stop:** press Ctrl+C in the load balancer's terminal to see the count for each server. Then stop the servers with `pkill -x server`, which stops every program named exactly `server`.

To send a single file, use `./client put <path> --config lb_config.json`, or `./client get <name> --config lb_config.json` to download one.

## What is in this repo

| Path | Contents |
|---|---|
| [`src/lb.cpp`](src/lb.cpp) | Load balancer |
| [`src/server.cpp`](src/server.cpp), [`src/worker.cpp`](src/worker.cpp), [`src/scheduler.cpp`](src/scheduler.cpp) | File server and its request queue |
| [`src/client.cpp`](src/client.cpp) | Client and load generator |
| [`include/`](include) | Config, protocol and queue headers |
| [`workload/`](workload) | Test files from 2 KB to 150 KB |
| `config_9001.json` to `config_9004.json` | Settings for each server |
| [`lb_config.json`](lb_config.json) | Client settings that point to the load balancer |
| `health*.log` | Health check logs |
| [`figs.py`](figs.py) | Draws the charts |

**Health log format:** `timestamp,backend,status,rtt_ms,queue_depth`, with the timestamp in milliseconds.

## Credits

- JSON parsing: [nlohmann/json](https://github.com/nlohmann/json).
