import re, collections

cur = None
cnt = collections.Counter()
order = []
for ln in open(r"out\_nids.txt", encoding="utf-8", errors="replace"):
    m = re.match(r"\s+(lib\S+)\s+v[\d.]+\s+id=", ln)
    if m:
        cur = m.group(1)
        order.append(cur)
        continue
    if cur and re.match(r"\s{2,}\S+\s+\d", ln):
        cnt[cur] += 1

print("librerias:", len(order), "NIDs contados:", sum(cnt.values()))
for k, v in cnt.most_common(12):
    print(f"  {k:28s} {v}")
print("  --- señalados ---")
for k in ("libSceAjm", "libSceNgs2", "libSceAudioOut", "libSceAudiodec", "libSceGnm",
          "libSceGnmDriver", "libSceGnmx", "libScePad", "libSceSaveData", "libSceFios2",
          "libScePosix", "libc"):
    print(f"  {k:28s} {cnt.get(k, 0)}")
