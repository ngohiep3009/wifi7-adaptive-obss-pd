#!/usr/bin/env bash

set -e
set -o pipefail

cd ~/wifi7-research/ns-3-dev

RESULT_DIR=~/wifi7-research/wifi7-adaptive-obss-pd/results/baseline-fixed-82

mkdir -p "$RESULT_DIR"

cp scratch/wifi7-two-bss.cc "$RESULT_DIR/"

for interval in 4 2 1 0.8 0.5 0.4 0.25 0.2
do
    echo ""
    echo "======================================"
    echo "Running interval = $interval ms"
    echo "======================================"

    rm -f wifi7-flowmon.xml

    ./ns3 run "scratch/wifi7-two-bss --obssPd=-82 --interval1=$interval --interval2=$interval --runtimeTest=0 --phyTest=0" \
        2>&1 | tee "$RESULT_DIR/interval_${interval}.log"

    if [ ! -s wifi7-flowmon.xml ]; then
        echo "FlowMonitor XML missing or empty."
        exit 1
    fi

    cp wifi7-flowmon.xml \
        "$RESULT_DIR/interval_${interval}.xml"

    cp wifi7-qos-windows.csv \
        "$RESULT_DIR/interval_${interval}_qos.csv"

    echo "Completed interval = $interval ms"
done

echo ""
echo "===== ALL EXPERIMENTS COMPLETED ====="
