SCHED=${1:-fcfs}
Q=${2:-""}

Q_FLAG=""
[ -n "$Q" ] && Q_FLAG="--quantum $Q"

mkdir -p files_9001 files_9002 files_9003 files_9004

./server --sched "$SCHED" --file ./files_9001 --config config_9001.json $Q_FLAG &
echo "backend 1 started (pid=$!)"

./server --sched "$SCHED" --file ./files_9002 --config config_9002.json $Q_FLAG &
echo "backend 2 started (pid=$!)"

./server --sched "$SCHED" --file ./files_9003 --config config_9003.json $Q_FLAG &
echo "backend 3 started (pid=$!)"

./server --sched "$SCHED" --file ./files_9004 --config config_9004.json $Q_FLAG &
echo "backend 4 started (pid=$!)"

echo "all backends started with sched=$SCHED"
