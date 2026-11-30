#!/bin/sh
# profile_report.sh LOGFILE  -- summary of the KiriKiri engine's profiler lines (KRKR_PROF /
# -krkrprof, src/Profile3dvn.cpp) in a log: the PC's stderr (console.log) or a logcat dump.
# Used by profile_android.sh; also works on the PC harness's console.log.
grep -a '(3DVN) prof' "$1" | sed 's/^.*(3DVN) prof/(3DVN) prof/' | awk '
function val(k,   i, s) {   # the value of key=... in this line (number part)
	for (i = 1; i <= NF; i++) if (index($i, k "=") == 1) { s = substr($i, length(k) + 2); return s + 0 }
	return 0
}
function bgval(k,   i, s) {   # sound=1.0+bg2.0 -> 2.0
	for (i = 1; i <= NF; i++) if (index($i, k "=") == 1) { s = $i; sub(/.*\+bg/, "", s); return s + 0 }
	return 0
}
function cnt(k,   i, s) {   # image=8.0(3) -> 3
	for (i = 1; i <= NF; i++) if (index($i, k "=") == 1) { s = $i; sub(/.*\(/, "", s); sub(/\).*/, "", s); return s + 0 }
	return 0
}
/prof: on,/ { start = $0; sub(/^\(3DVN\) prof: /, "", start); next }
/prof slow:/ {
	nslow++
	ms = $4 + 0
	line = $0; sub(/^\(3DVN\) prof slow: /, "", line)
	slow[nslow] = line; slowms[nslow] = ms
	where = line; sub(/^[^|]* at /, "", where); sub(/ *\|.*/, "", where); sub(/:.*/, "", where)
	slowat[where]++
	next
}
/prof: t=/ {
	t = val("t"); dt = t - lastt; if (dt <= 0) dt = t; lastt = t
	n++
	fps = val("fps"); pres = val("presents")
	where = $0; sub(/.*\| at /, "", where); sub(/:.*/, "", where)
	for (p = 1; p <= np; p++) { v = val(ph[p]); all[p] += v; if (v > allmax[p]) allmax[p] = v }
	images += cnt("image"); imagems += val("image") * dt
	bgimages += cnt("bgimage"); bgimagems += val("bgimage") * dt
	soundbg += bgval("sound"); moviebg += bgval("movie")
	cpu = val("cpu"); main = val("main"); busy = val("busy")
	cpus += cpu; if (cpu > cpumax) cpumax = cpu
	if (val("maxpass") > maxpass) { maxpass = val("maxpass"); maxpassat = where }
	if (pres > 0) {
		na++; fpss += fps; if (na == 1 || fps < fpsmin) fpsmin = fps
		wf += val("work/frame"); busys += busy; mains += main; acpus += cpu
		for (p = 1; p <= np; p++) act[p] += val(ph[p])
		for (h = 1; h <= nh; h++) hact[h] += hval(h)
		sa[where]++; sbusy[where] += busy; scpu[where] += cpu; sfps[where] += fps
	}
	next
}
function hval(h,   i, s, seen) {   # the hires part: keys after "hires ms/s:"
	seen = 0
	for (i = 1; i <= NF; i++) {
		if ($i == "hires") seen = 1
		if (seen && index($i, hk[h] "=") == 1) { s = substr($i, length(hk[h]) + 2); return s + 0 }
	}
	return 0
}
BEGIN {
	np = split("events text compose trans upload present image sound movie", ph, " ")
	nh = split("compose mask uploadG overlay uploadOv", hk, " ")
}
END {
	if (!n) { print "no profiler lines (is -krkrprof / KRKR_PROF on, and the build new enough?)"; exit }
	print "KiriKiri engine profile: " n " periods (" lastt " s), " na " with pictures drawn"
	if (start != "") print "start: " start
	printf "\nwhile drawing (periods with fps > 0): fps avg %.1f (min %.1f), main loop work per picture %.1f ms,\n", fpss / na, fpsmin, wf / na
	printf "  main thread busy %.0f%% (CPU %.0f%%), process CPU %.0f%% (100%% = one core)\n", busys / na, mains / na, acpus / na
	printf "all periods: process CPU avg %.0f%%, max %.0f%%; longest pass %.1f ms (in %s)\n", cpus / n, cpumax, maxpass, maxpassat
	printf "\n%-9s %12s %12s %12s\n", "phase", "ms/s drawing", "ms/s all", "max ms/s"
	for (p = 1; p <= np; p++) printf "%-9s %12.1f %12.1f %12.1f\n", ph[p], na ? act[p] / na : 0, all[p] / n, allmax[p]
	printf "(1000 ms/s = one core; main thread only, own time: a transition inside composition is trans)\n"
	printf "other threads, ms/s avg: sound decoding %.1f, movie %.1f; images loaded off the main thread: %d (%.0f ms)\n", soundbg / n, moviebg / n, bgimages, bgimagems
	printf "images loaded on the main thread: %d, %.0f ms in all (%.1f ms each)\n", images, imagems, images ? imagems / images : 0
	printf "hi-res text inside present, ms/s while drawing:"
	for (h = 1; h <= nh; h++) printf " %s %.1f", hk[h], na ? hact[h] / na : 0
	printf "\n\nper scenario file (periods with pictures): periods, fps, main busy %%, process CPU %%\n"
	for (w in sa) printf "  %-24s %3d  %5.1f  %4.0f%%  %4.0f%%\n", w, sa[w], sfps[w] / sa[w], sbusy[w] / sa[w], scpu[w] / sa[w]
	printf "\nslow passes (> 50 ms): %d", nslow
	if (nslow) {
		printf "; per scenario file:"; for (w in slowat) printf " %s %d", w, slowat[w]
		printf "\nslowest:\n"
		for (k = 1; k <= 12 && k <= nslow; k++) {   # selection of the slowest
			b = 0; for (i = 1; i <= nslow; i++) if (!used[i] && (b == 0 || slowms[i] > slowms[b])) b = i
			used[b] = 1; print "  " slow[b]
		}
	} else printf "\n"
}'
