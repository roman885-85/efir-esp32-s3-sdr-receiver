#!/usr/bin/env python3
"""Markdown → PDF: markdown (python-модуль) → HTML зі стилями → Google Chrome headless --print-to-pdf.
Запускати після `source env.sh`: модуль markdown є лише в python оточення ESP-IDF (~/.espressif/python_env), не в pybin.
md2pdf.py вихід.pdf файл1.md [файл2.md ...]   (кілька файлів — одна книжка, кожен з нової сторінки)"""
import os, subprocess, sys, tempfile
import markdown
def find_chrome():  # Chrome/Chromium/Edge: змінна CHROME або звичні місця на macOS, Linux, Windows
    import shutil
    for c in (os.environ.get("CHROME"), "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
              shutil.which("google-chrome"), shutil.which("chromium"), shutil.which("chromium-browser"), shutil.which("chrome"),
              r"C:\Program Files\Google\Chrome\Application\chrome.exe", r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"):
        if c and os.path.isfile(c):
            return c
    sys.exit("Не знайдено Chrome/Chromium/Edge — вкажіть шлях у змінній CHROME")
CHROME = find_chrome()
CSS = """body{font-family:-apple-system,'Helvetica Neue',Arial,sans-serif;font-size:11pt;line-height:1.4;max-width:900px;margin:24px auto;color:#111}
h1{font-size:20pt;border-bottom:2px solid #345;padding-bottom:4px} h2{font-size:15pt;margin-top:22px;color:#234} h3{font-size:12.5pt}
code,pre{font-family:Menlo,monospace;font-size:9.5pt} pre{background:#f4f6f8;padding:8px;border-radius:4px;white-space:pre-wrap}
table{border-collapse:collapse;margin:8px 0;font-size:10pt} th,td{border:1px solid #bbb;padding:3px 6px;vertical-align:top} th{background:#eef}
.page{page-break-before:always} img{max-width:100%}"""
out = sys.argv[1]; files = sys.argv[2:]
parts = []
for i, f in enumerate(files):
    html = markdown.markdown(open(f, encoding="utf-8").read(), extensions=["tables", "fenced_code"])
    parts.append(('<div class="page">' if i else "<div>") + html + "</div>")
base = "file://" + os.path.dirname(os.path.abspath(files[0])).replace(os.sep, "/") + "/"  # відносні картинки — від теки першого файлу
doc = f'<!doctype html><html lang="uk"><head><meta charset="utf-8"><base href="{base}"><title>{os.path.basename(out)}</title><style>{CSS}</style></head><body>' + "".join(parts) + "</body></html>"
tmp = tempfile.mkdtemp(); h = os.path.join(tmp, "doc.html"); open(h, "w", encoding="utf-8").write(doc)
r = subprocess.run([CHROME, "--headless=new", "--disable-gpu", "--no-sandbox", f"--user-data-dir={tmp}/profile", "--no-pdf-header-footer",
                    f"--print-to-pdf={os.path.abspath(out)}", "file://" + h], capture_output=True, text=True, timeout=600)  # книга з усіма знімками рендериться довше 2 хв
ok = os.path.exists(out) and os.path.getsize(out) > 1000
print(("PDF %s: %d байт" % (out, os.path.getsize(out))) if ok else ("не вийшло: " + r.stderr[-400:]))
