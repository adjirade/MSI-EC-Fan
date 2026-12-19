#!/bin/bash
# fan-log.sh [duration_seconds] [interval_seconds]
#
# Samples the MSI EC fan/temperature sysctls plus the GPU figures, so a change can be compared with
# numbers instead of memory: a repaste, a lower package limit, a lower refresh rate, a different fan
# curve. No root needed.
#
#   bash driver/msi-ec-fan/tools/fan-log.sh 300 10
#
# Prints one line per sample, then min/avg/max. The EC temperature is the sensor the EC fan curve
# follows; the fans themselves are controlled by the EC and cannot be set from macOS.
set -uo pipefail

DUR=${1:-300}
STEP=${2:-10}
OUT=$(mktemp /tmp/fan-log.XXXXXX)
trap 'rm -f "$OUT"' EXIT

value() { sysctl -n "$1" 2>/dev/null || echo -1; }

printf '%-9s %-5s %-6s %-6s %-6s %-6s %-5s\n' time EC_C fan1 fan2 gpu_C gpu_W load
end=$(( $(date +%s) + DUR ))
while [ "$(date +%s)" -lt "$end" ]; do
    ec=$(value kern.msifanec)
    f1=$(value kern.msifanrpm0)
    f2=$(value kern.msifanrpm1)
    gt=$(value kern.nvgputemp)
    gp=$(( $(value kern.nvgpupower) / 1000 ))
    load=$(sysctl -n vm.loadavg | awk '{print $2}')
    printf '%-9s %-5s %-6s %-6s %-6s %-6s %-5s\n' "$(date +%H:%M:%S)" "$ec" "$f1" "$f2" "$gt" "$gp" "$load"
    echo "$ec $f1 $f2 $gt $gp" >> "$OUT"
    sleep "$STEP"
done

echo
echo "min/avg/max"
awk '{for(i=1;i<=NF;i++){if(NR==1||$i<min[i])min[i]=$i;if(NR==1||$i>max[i])max[i]=$i;s[i]+=$i}}
     END{n=NR
         printf "EC   %d / %d / %d C\n", min[1], s[1]/n, max[1]
         printf "fan1 %d / %d / %d rpm\n", min[2], s[2]/n, max[2]
         printf "fan2 %d / %d / %d rpm\n", min[3], s[3]/n, max[3]
         printf "gpu  %d / %d / %d C\n", min[4], s[4]/n, max[4]
         printf "gpu  %d / %d / %d W\n", min[5], s[5]/n, max[5]}' "$OUT"
