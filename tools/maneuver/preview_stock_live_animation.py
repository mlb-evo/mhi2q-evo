#!/usr/bin/env python3
"""Package CPU receiver frames from production maneuver timing into an offline viewer.

No GPU shading, HU connection or deployment. Original PNG bytes are read only
from the hash-pinned saved firmware; all generated outputs stay under build/.
"""
import base64
import html
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.embed_stock_renderer_resources import payloads

NAMES = {1: "Прямо", 2: "Поворот", 3: "Разворот", 4: "Слияние", 5: "Съезд",
         6: "Круговое движение", 7: "Прибытие", 8: "Смена полосы", 9: "Выезд с круга"}
STAGES = {"appearance": "Появление", "distance": "Подъезд к манёвру",
          "handoff": "Смена манёвра", "settling": "Завершение перехода"}


def render(directory):
    data = json.loads((directory / 'replay.json').read_text())
    frames = data['frames']
    if not frames or any(frame['error'] for frame in frames):
        raise ValueError('Replay is empty or contains a geometry failure')
    originals = {name: raw for name, _, raw in payloads(ROOT / 'local_logs/stock-rgi-20261108/files/navigation')}
    arrivals = ['data:image/png;base64,' + base64.b64encode(originals[name]).decode('ascii')
                for name in ('mib_destination.png', 'mib_destination_left.png', 'mib_destination_right.png')]
    page = '''<!doctype html><html lang="ru"><meta charset="utf-8">
<title>Новый рендер — цикл манёвров</title>
<style>body{margin:0;background:#16191e;color:#eef1f7;font:16px system-ui;display:grid;place-content:center;min-height:100vh;padding:24px;box-sizing:border-box}main{max-width:760px}h1{font-size:25px}canvas{width:656px;max-width:100%;aspect-ratio:328/181;background:#252930;border:1px solid #414751}button,select{font:inherit;background:#303742;color:inherit;border:1px solid #657083;border-radius:6px;padding:8px}input{width:100%;margin:16px 0}p{line-height:1.5;color:#bcc7d9}#time{font-variant-numeric:tabular-nums}footer{font-size:13px;color:#a1acbd;max-width:700px}nav{display:flex;gap:12px;align-items:center;flex-wrap:wrap}</style>
<main><h1>Новый рендер: манёвры и переходы</h1>
<p id="label"></p><canvas id="view" width="656" height="362"></canvas>
<input id="seek" aria-label="Положение в записи" type="range" min="0" step="1" value="0">
<nav><button id="play">Пауза</button><button id="restart">Сначала</button><select id="chapter" aria-label="Этап"></select><span id="time"></span></nav>
<p id="checks"></p><footer>Запись действующего кода анимации: новая геометрия и штатная XML-камера. Плоские цвета и приблизительная прозрачность; оригинальные GPU-материалы, тени и панель полос здесь не исполняются. Прибытие — оригинальные PNG с дорогой, площадкой и флагом, выбранные штатным XML. Переход камеры и обрезка восстановлены; сокращение входящего участка привязано к метрам CarPlay. Появление использует штатную линейную прозрачность и 300 мс из XML. Смена манёвров синхронизирована с XML-таймером камеры (1500 мс); соединение схем остаётся проектным. Цвет стрелки читается из оригинального XML; расстояние управляет её геометрической обрезкой.</footer></main>
<script>const replay=__DATA__, names=__NAMES__, stages=__STAGES__;
const images=__ARRIVALS__.map(src=>{const img=new Image();img.src=src;return img;});
const canvas=document.getElementById('view'),ctx=canvas.getContext('2d'),seek=document.getElementById('seek'),chapter=document.getElementById('chapter');
ctx.scale(2,2);ctx.imageSmoothingEnabled=false;
const frames=replay.frames,first=frames[0].time,last=frames.at(-1).time;
seek.max=frames.length-1;
let index=0,playing=true,position=first,previous=performance.now(),currentChapter=-1;
const chapters=[];
frames.forEach((f,i)=>{const key=f.stage+':'+f.icons.join(',');if(i===0||key!==frames[i-1].stage+':'+frames[i-1].icons.join(',')){chapters.push(i);const o=document.createElement('option');o.value=i;o.textContent=(stages[f.stage]||f.stage)+' · '+names[f.icons[0]]+(f.icons[1]?' → '+names[f.icons[1]]:'');chapter.appendChild(o);}});
function paint(){const f=frames[index];ctx.globalAlpha=1;ctx.fillStyle='#252930';ctx.fillRect(0,0,328,181);ctx.save();ctx.beginPath();ctx.rect(59,27,210,153);ctx.clip();for(const t of f.triangles){ctx.globalAlpha=t[7];ctx.fillStyle='#'+t[6].toString(16).padStart(6,'0');ctx.beginPath();ctx.moveTo(t[0],t[1]);ctx.lineTo(t[2],t[3]);ctx.lineTo(t[4],t[5]);ctx.closePath();ctx.fill();if(t[7]>=.999){ctx.strokeStyle=ctx.fillStyle;ctx.lineWidth=.25;ctx.stroke();}}for(const art of f.artwork){const img=images[art[3]];if(img.complete){ctx.globalAlpha=art[2];ctx.drawImage(img,art[0],art[1],210,153);}}ctx.restore();ctx.globalAlpha=1;seek.value=index;document.getElementById('label').textContent=(stages[f.stage]||f.stage)+' · '+names[f.icons[0]]+(f.icons[1]?' → '+names[f.icons[1]]:'');document.getElementById('time').textContent=(position-first).toFixed(1)+' / '+(last-first).toFixed(1)+' с';let c=0;while(c+1<chapters.length&&chapters[c+1]<=index)c++;if(currentChapter!==c){chapter.value=chapters[c];currentChapter=c;}}
function jump(i){index=Number(i);position=frames[index].time;previous=performance.now();paint();}
seek.oninput=()=>jump(seek.value);chapter.onchange=()=>jump(chapter.value);
document.getElementById('play').onclick=()=>{playing=!playing;document.getElementById('play').textContent=playing?'Пауза':'Продолжить';previous=performance.now();};
document.getElementById('restart').onclick=()=>jump(0);
document.getElementById('checks').textContent=replay.checks.frames.toLocaleString('ru')+' кадров проверено · '+replay.checks.handoffs+' переходов без ошибок';
function tick(now){if(playing){position+=(now-previous)/1000;if(position>last){position=first;index=0;}while(index+1<frames.length&&frames[index+1].time<=position)index++;paint();}previous=now;requestAnimationFrame(tick);}
images.forEach(img=>img.onload=paint);paint();requestAnimationFrame(tick);</script></html>'''
    page = page.replace('__DATA__', json.dumps(data, separators=(',', ':')))
    page = page.replace('__NAMES__', json.dumps(NAMES)).replace('__STAGES__', json.dumps(STAGES))
    page = page.replace('__ARRIVALS__', json.dumps(arrivals))
    (directory / 'replay.html').write_text(page)
    # One settled snapshot per family for a small reviewable contact sheet.
    selected = {}
    for frame in frames:
        if frame['stage'] in ('progress', 'settling'):
            selected[frame['icons'][0]] = frame
    lines = ["<svg xmlns='http://www.w3.org/2000/svg' width='1044' height='698' viewBox='0 0 1044 698'>",
             "<rect width='1044' height='698' fill='#16191e'/>",
             "<text x='12' y='23' fill='#eeeeee' font-family='sans-serif' font-size='15'>Production animation replay · CPU projection · original arrival PNGs · no GPU shading</text>",
             "<defs><clipPath id='crop'><rect x='59' y='27' width='210' height='153'/></clipPath></defs>"]
    for i, (icon, frame) in enumerate(sorted(selected.items())):
        x, y = 12 + (i % 3) * 348, 43 + (i // 3) * 218
        lines.append("<g transform='translate(%d,%d)'><text y='13' fill='#eeeeee' font-family='sans-serif' font-size='13'>%s</text><g transform='translate(0,22)'><rect width='328' height='181' fill='#252930'/><g clip-path='url(#crop)'>" % (x, y, html.escape(NAMES[icon])))
        for t in frame['triangles']:
            stroke = " stroke='#%06x' stroke-width='.15'" % t[6] if t[7] >= .999 else ""
            lines.append(("<polygon points='%g,%g %g,%g %g,%g' fill='#%06x' opacity='%g'" % tuple(t)) + stroke + "/>")
        for fx, fy, alpha, kind in frame['artwork']:
            lines.append("<image href='%s' x='%g' y='%g' width='210' height='153' opacity='%g'/>" % (arrivals[kind], fx, fy, alpha))
        lines.append('</g></g></g>')
    lines.append('</svg>')
    (directory / 'overview.svg').write_text('\n'.join(lines))
    print(json.dumps(data['checks']))


if __name__ == '__main__':
    render(ROOT / 'build/stock-animation')
