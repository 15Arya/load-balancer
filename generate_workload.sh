WORKLOAD_DIR="./workload"
mkdir -p "$WORKLOAD_DIR"

make_short_lines() {
    local fname="$1"
    local target="$2"
    local file="$WORKLOAD_DIR/$fname"
    > "$file"   
    local line="ABCDEFGHIJKLMNOPQRSTUVWXYZ abcdefghijklmnopqrstuvwxyz 0123456789!!"
    local written=0
    while [ "$written" -lt "$target" ]; do
        echo "$line" >> "$file"
        written=$(wc -c < "$file")
    done
    echo "created $file ($(wc -c < "$file") bytes, short lines)"
}

make_mixed_long_file() {
    local fname="$1"
    local target="$2"
    local linesize="$3"
    local file="$WORKLOAD_DIR/$fname"
    > "$file"

    python3 -c "print('X' * $linesize)" >> "$file"

    local line="ABCDEFGHIJKLMNOPQRSTUVWXYZ abcdefghijklmnopqrstuvwxyz 0123456789!!"
    local written=$(wc -c < "$file")
    while [ "$written" -lt "$target" ]; do
        echo "$line" >> "$file"
        written=$(wc -c < "$file")
    done
    echo "created $file ($(wc -c < "$file") bytes, contains line > Q)"
}

make_short_lines "small_short.txt"   2048
make_short_lines "medium_short.txt"  30720
make_short_lines "large_short.txt"   153600

make_mixed_long_file "medium_long.txt" 30720  10000
make_mixed_long_file "large_long.txt"  153600 10000

echo "Workload generation complete."