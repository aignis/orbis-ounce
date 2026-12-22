import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gpu_pass_map as g

P = "[GPU_PASS_MAP] final=0 frame=%d submit=%d pass=%d rt_fmt=%d ds_fmt=%d w=%d h=%d draws=%d t0_ns=%d t1_ns=%d"

# 1 frame (compatibilidad)
L = [P % (1, 1, 0, 37, 126, 1920, 1080, 10, 1000, 3000), "ruido",
     P % (1, 1, 1, 37, 126, 1920, 1080, 5, 4000, 5000),
     P % (1, 2, 0, 0, 126, 512, 512, 2, 5000, 6000)]
s = g.summarize(g.parse(L))
assert s['passes'] == 3 and s['frames'] == 1 and s['work_ns'] == 4000
assert s['gaps_ns'] == 1000 and s['span_ns'] == 5000
assert s['top'][0]['work_ns'] == 3000 and s['top'][0]['draws'] == 15
assert s['top'][0]['cp_ns'] == 0 and s['top'][0]['queries'] == 0

# multi-frame con hueco enorme entre frames + cp_ns/queries
M = L + [(P % (60, 1, 0, 37, 126, 1920, 1080, 4, 5000000000, 5000002000)) + " cp_ns=700 queries=3",
         (P % (60, 1, 1, 37, 126, 1920, 1080, 6, 5000003000, 5000004000)) + " cp_ns=300 queries=2"]
s = g.summarize(g.parse(M))
assert s['frames'] == 2 and s['passes'] == 5
assert s['gaps_ns'] == 2000 and s['span_ns'] == 5000 + 4000, s
assert s['work_ns'] == 7000
assert s['gaps_ns_per_frame'] == 1000 and s['span_ns_per_frame'] == 4500
t = [x for x in s['top'] if x['w'] == 1920][0]
assert t['cp_ns'] == 1000 and t['queries'] == 5 and t['passes'] == 4

# PASS_MAP_TOP (ultimo frame) y L2_PASS_TIMING
T = "[PASS_MAP_TOP] final=0 frame=%d by=%s rank=%d rt_fmt=37 ds_fmt=126 w=1920 h=1080 passes=2 draws=9 queries=4 cp_ns=%d gpu_ns=%d dropped=0"
X = [T % (60, 'cp_ns', 1, 500, 100), T % (180, 'cp_ns', 2, 400, 90), T % (180, 'cp_ns', 1, 900, 80),
     T % (180, 'gpu_ns', 1, 10, 800),
     "[L2_PASS_TIMING] window=1 sub=10 match=7 nomatch=3 hooks=(ab30:1,b260:2,e6500:3,nodcb:0,evict:0) "
     "per_sub=(setrt:1.0[1..2],n_ab30:0.0[0..0],n_b260:0.0[0..0],n_6500:0.0[0..0]) "
     "dt_first_close_us=(n:5,avg:11,min:1,max:30,h:1/1/1/1/1/0/0/0) "
     "dt_mid_close_us=(n:5,avg:22,min:1,max:30,h:1/1/1/1/1/0/0/0) "
     "dt_last_end_us=(n:5,avg:33,min:1,max:30,h:1/1/1/1/1/0/0/0)"]
e = g.parse_extra(X)
assert e['top_frame'] == 180
assert [t['rank'] for t in e['top']['cp_ns']] == [1, 2] and e['top']['cp_ns'][0]['cp_ns'] == 900
assert e['top']['gpu_ns'][0]['gpu_ns'] == 800
l = e['l2']
assert l['match'] == 7 and l['nomatch'] == 3 and l['hooks'].startswith('(ab30:1')
assert (l['dt_first_us'], l['dt_mid_us'], l['dt_last_us']) == (11, 22, 33)
assert g.parse_extra(L)['l2'] is None and g.parse_extra(L)['top'] == {}
print('PASS')
