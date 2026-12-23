WORKLOAD_DIR="./workload"
RESULTS_DIR="./results_lb"
REQUESTS=1000
CONFIG="config.json"
LB_CONFIG="lb_config.json"

mkdir -p "$RESULTS_DIR"
mkdir -p files_9001 files_9002 files_9003 files_9004

echo "creating slow backend config..."
cp config_9001.json config_9001_slow.json
python3 -c "
import json
with open('config_9001_slow.json') as f:
    cfg = json.load(f)
cfg['server']['server_threads'] = 1
with open('config_9001_slow.json', 'w') as f:
    json.dump(cfg, f, indent=2)
"

start_backends() {
    pkill -9 server 2>/dev/null
    sleep 1

    ./server --sched fcfs --file ./files_9001 \ --config config_9001_slow.json &
    echo "backend 0 started SLOW (pid=$!) 1 thread"

    ./server --sched fcfs --file ./files_9002 \ --config config_9002.json &
    echo "backend 1 started (pid=$!) 4 threads"

    ./server --sched fcfs --file ./files_9003 \ --config config_9003.json &
    echo "backend 2 started (pid=$!) 4 threads"

    ./server --sched fcfs --file ./files_9004 \ --config config_9004.json &
    echo "backend 3 started (pid=$!) 4 threads"
}

run_lb_one() {
    local algo="$1"
    local log="$RESULTS_DIR/lb_${algo}.log"
    local health="$RESULTS_DIR/health_${algo}.log"

    echo ""
    echo "━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━"
    echo "  algo: $algo"
    echo "━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━"
    
    start_backends
    
    kill -9 "$lb_pid" 2>/dev/null
    sleep 1
    ./lb --config "$CONFIG" \ --algo "$algo" \ --health-log "$health" \ > "$log" 2>&1 &
    local lb_pid=$!
    echo "lb started (pid=$lb_pid) algo=$algo"
    sleep 3

    if ! kill -0 "$lb_pid" 2>/dev/null; then
        echo "ERROR: lb failed to start"
        cat "$log"
        return 1
    fi
    
    echo "running $REQUESTS requests through lb..."
    ./client load "$WORKLOAD_DIR" \ --requests "$REQUESTS" \ --config "$LB_CONFIG"
    echo "client done"
    sleep 2

    kill -SIGTERM "$lb_pid" 2>/dev/null
    sleep 2
    kill -9 "$lb_pid" 2>/dev/null
    wait "$lb_pid" 2>/dev/null

    pkill -SIGTERM server 2>/dev/null
    sleep 2
    pkill -9 server 2>/dev/null

    echo "results saved to $log"
    echo ""
    echo "── per backend counts ──"
    grep "backend" "$log"
    echo "── total ──"
    grep "total" "$log"
}

run_lb_one "least-queue"
run_lb_one "least-conn"

echo ""
echo "━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━"
echo "  all lb experiments done"
echo "  results in $RESULTS_DIR/"
echo "━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━"

echo ""
echo "── SUMMARY ──────────────────────────────"
for algo in least-queue least-conn; do
    echo ""
    echo "  $algo:"
    grep "backend\|total" "$RESULTS_DIR/lb_${algo}.log"
done
echo "─────────────────────────────────────────"