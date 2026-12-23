# Part B - Load Balancer

## Build

make clean && make

This produces three binaries:
- `./server` — backend server (Part A)
- `./client` — client (Part A)
- `./lb`     — load balancer

## Dependencies
- g++ with C++17 support
- nlohmann/json.hpp (vendored in nlohmann/)

## Configuration

### `config.json`
Main config file used by the load balancer:
```json
{
  "server": {
    "ip": "127.0.0.1",
    "port": 9000,
    "server_threads": 4,
    "client_threads": 8
  },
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
```

### `lb_config.json`
Client config for Part B - points client at LB instead of server:
```json
{
  "server": {
    "ip": "127.0.0.1",
    "port": 8000,
    "server_threads": 4,
    "client_threads": 8
  }
}
```

### Backend configs
Each backend has its own config file with a distinct port:
config_9001.json - backend 0 (port 9001)
config_9002.json - backend 1 (port 9002)
config_9003.json - backend 2 (port 9003)
config_9004.json - backend 3 (port 9004)

## Running

### Step 1 - generate workload files
- chmod +x generate_workload.sh
- ./generate_workload.sh

### Step 2 - start backends
- chmod +x start_backends.sh
- ./start_backends.sh fcfs

### Step 3 - start load balancer

# with least-queue algorithm
- ./lb --config config.json --algo least-queue --health-log health.log

# with least-conn algorithm
- ./lb --config config.json --algo least-conn --health-log health.log


### Step 4 - run client through load balancer
- ./client load ./workload --requests 1000 --config lb_config.json

### Step 5 - stop everything
- chmod +x stop_backends.sh
- ./stop_backends.sh

## Load Balancer Flags

| Flag | Required | Default | Meaning |
|---|---|---|---|
| `--config` | no | config.json | config file path |
| `--algo` | no | least-queue | selection algorithm |
| `--health-log` | no | health.log | health log output path |

## Selection Algorithms (B12)

### `least-queue` - probe-cadence state
Picks backend with lowest queue depth from last HEALTH probe.
Queue depth is refreshed once per `health_interval_ms` (default 1000ms).
Between probes the LB has no knowledge of new requests arriving.

### `least-conn` - real-time state
Picks backend with lowest number of currently in-flight requests.
Updated on every request dispatch and completion.
Always reflects current load accurately.

## Health Checking (B7-B10)

- One health checker thread per backend runs independently
- Each thread probes its backend every `health_interval_ms`
- Probe sends `HEALTH\n`, reads `OK <queue_depth>\n`
- Failed probe marks backend unhealthy - excluded from selection
- Successful probe after failure marks backend healthy again
- All probe results logged to health log file

### Health log format (B9)

timestamp,backend,status,rtt_ms,queue_depth
11957109,0,healthy,0.5,2
11957109,1,down,1000.0,0

## Experiments

### B13 - Algorithm comparison
Run with one slow backend (server_threads=1) and three fast (server_threads=4):

- ./run_lb_experiments.sh

Results:
                    least-queue    least-conn

backend 0 (slow)     448 (44%)      228 (23%)
backend 1 (fast)     557 (55%)      272 (27%)
backend 2 (fast)     0 (0%)         263 (26%)
backend 3 (fast)     0 (0%)         242 (24%)


### B14 - Fault injection
Kill one backend mid-run:

# find backend pid
- lsof -i :9003

# kill it
- kill -9 <pid>

# restart it
- ./server --sched fcfs --file ./files_9003 --config config_9003.json &


Results:
- Detection time: < 1000ms (within one health interval)
- Re-entry time:  < 1000ms (within one health interval)
- Failed requests: non-zero during detection window

## Design Choices

### Concurrency (B4)
Each client connection handled in a new thread - acceptor loop
never blocks on request handling.

### Graceful shutdown (B5)
On SIGINT or SIGTERM:
- stop accepting new connections
- join all in-flight client threads
- stop health checker threads
- print per-backend request counts
- close health log

### Backend failure handling (B6)
- failure before response -> send ERR to client
- failure after response started -> close client connection

### Thread per backend health checker
One thread per backend ensures a slow probe on one backend
never delays probes on others (B7).