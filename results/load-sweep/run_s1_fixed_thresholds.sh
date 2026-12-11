#!/usr/bin/env bash

set -euo pipefail

cd ~/wifi7-research/ns-3-dev

RESULT_DIR=~/wifi7-research/wifi7-adaptive-obss-pd/results/s1-fixed-thresholds

mkdir -p "$RESULT_DIR"

THRESHOLDS=(-82 -77 -72 -67 -62)
INTERVALS=(4 2 1 0.8 0.5 0.4 0.25 0.2)

cp scratch/wifi7-two-bss.cc "$RESULT_DIR/"

for threshold in "${THRESHOLDS[@]}"
do
    THRESHOLD_DIR="$RESULT_DIR/obss_pd_${threshold}"
    mkdir -p "$THRESHOLD_DIR"

    for interval in "${INTERVALS[@]}"
    do
        echo ""
        echo "======================================"
        echo "OBSS/PD = $threshold dBm"
        echo "Interval = $interval ms"
        echo "======================================"

        rm -f wifi7-flowmon.xml wifi7-qos-windows.csv

        ./ns3 run "scratch/wifi7-two-bss --obssPd=$threshold --interval1=$interval --interval2=$interval --runtimeTest=0 --phyTest=0" \
            2>&1 | tee "$THRESHOLD_DIR/interval_${interval}.log"

        test -s wifi7-flowmon.xml
        test -s wifi7-qos-windows.csv

        cp wifi7-flowmon.xml "$THRESHOLD_DIR/interval_${interval}.xml"
        cp wifi7-qos-windows.csv "$THRESHOLD_DIR/interval_${interval}_qos.csv"

        echo "Completed."
    done
done

echo ""
echo "===== S1 FIXED-THRESHOLD EXPERIMENTS COMPLETED ====="
