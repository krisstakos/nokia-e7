#!/bin/sh
# Fake GPS for EKA2L1 (patch 0006): the emulator reads its position from
# .eka/gps.txt about once a second ("lat lon [alt_m] [speed_mps] [course_deg] [accuracy_m]").
#
#   fake-gps.sh LAT LON [ALT] [ACC_M]              fixed position (accuracy default 5 m)
#   fake-gps.sh route LAT1 LON1 LAT2 LON2 [KMH]    move in a straight line (default 30 km/h), then stay
#   fake-gps.sh off                                no fix (GPS without signal)
set -e
F=${EKA_DATA:-$(cd "$(dirname "$0")/../.." && pwd)/.eka}/gps.txt

case "$1" in
off)
    rm -f "$F"; echo "GPS off"; exit 0 ;;
route)
    shift
    [ $# -ge 4 ] || { echo "usage: $0 route LAT1 LON1 LAT2 LON2 [KMH]" >&2; exit 2; }
    awk -v a="$1" -v b="$2" -v c="$3" -v d="$4" -v kmh="${5:-30}" -v f="$F" 'BEGIN {
        pi = atan2(0, -1); r = 6371000
        dlat = (c - a) * pi / 180; dlon = (d - b) * pi / 180
        x = dlon * cos((a + c) / 2 * pi / 180); dist = sqrt(x * x + dlat * dlat) * r
        course = (atan2(x, dlat) * 180 / pi + 360) % 360
        mps = kmh / 3.6; n = int(dist / mps); if (n < 1) n = 1
        printf "route %.0f m, %d s, course %.0f deg\n", dist, n, course
        for (i = 0; i <= n; i++) {
            t = i / n
            printf "%.7f %.7f 200 %.2f %.1f 5\n", a + (c - a) * t, b + (d - b) * t, (i < n ? mps : 0), course > f
            close(f)
            system("sleep 1")
        }
    }' ;;
*)
    [ $# -ge 2 ] || { sed -n 2,8p "$0"; exit 2; }
    printf '%s %s %s 0 0 %s\n' "$1" "$2" "${3:-200}" "${4:-5}" > "$F"
    echo "GPS fix: $(cat "$F")" ;;
esac
