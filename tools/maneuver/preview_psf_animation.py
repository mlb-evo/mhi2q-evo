#!/usr/bin/env python3
"""Offline PSF transition viewer. CPU triangles/camera/colors, no GPU shader emulation.

Uses system Cairo for SVG and PNG; no firmware process or network access.
"""
import argparse
import ctypes as C
from ctypes.util import find_library
import json
from pathlib import Path


def render(directory):
    data = json.loads((directory / 'animation.json').read_text())
    frames = data['frames']
    if not frames or any(frame['error'] for frame in frames):
        raise ValueError('Empty or failed animation')
    library = find_library('cairo')
    if not library:
        raise RuntimeError('System Cairo is required for the local preview')
    cairo = C.CDLL(library)
    def api(name, result, *args):
        f = getattr(cairo, 'cairo_' + name)
        f.restype, f.argtypes = result, args
        return f
    ptr, number = C.c_void_p, C.c_double
    svg = api('svg_surface_create', ptr, C.c_char_p, number, number)
    image = api('image_surface_create', ptr, C.c_int, C.c_int, C.c_int)
    create = api('create', ptr, ptr)
    destroy = api('destroy', None, ptr)
    finish = api('surface_destroy', None, ptr)
    png = api('surface_write_to_png', C.c_int, ptr, C.c_char_p)
    status = api('surface_status', C.c_int, ptr)
    rgb = api('set_source_rgba', None, ptr, number, number, number, number)
    rectangle = api('rectangle', None, ptr, number, number, number, number)
    move = api('move_to', None, ptr, number, number)
    line = api('line_to', None, ptr, number, number)
    scale = api('scale', None, ptr, number, number)
    translate = api('translate', None, ptr, number, number)
    font = api('set_font_size', None, ptr, number)
    text = api('show_text', None, ptr, C.c_char_p)
    actions = {name: api(name, None, ptr) for name in ('save', 'restore', 'clip', 'fill', 'close_path', 'paint')}
    width, height = 1044, 290
    handoff = [f for f in frames if f['stage'] == 'psf_handoff']
    selected = [frames[0], handoff[len(handoff) // 2], next(f for f in frames if f['stage'] == 'psf_next')]
    def draw(surface, factor):
        ctx = create(surface)
        scale(ctx, factor, factor)
        rgb(ctx, .075, .085, .1, 1)
        actions['paint'](ctx)
        rgb(ctx, .92, .94, .98, 1)
        font(ctx, 18)
        move(ctx, 12, 27)
        text(ctx, b'Production PSF geometry and transition')
        for i, (label, frame) in enumerate(zip(('Current PSF scene', 'PSF handoff', 'Committed next PSF scene'), selected)):
            actions['save'](ctx)
            translate(ctx, 12 + i * 348, 57)
            rgb(ctx, .9, .92, .96, 1)
            font(ctx, 13)
            move(ctx, 0, -9)
            text(ctx, label.encode())
            rgb(ctx, .145, .16, .19, 1)
            rectangle(ctx, 0, 0, 328, 181)
            actions['fill'](ctx)
            rectangle(ctx, 59, 27, 210, 153)
            actions['clip'](ctx)
            for triangle in frame['triangles']:
                color = triangle[6]
                rgb(ctx, ((color >> 16) & 255) / 255, ((color >> 8) & 255) / 255,
                    (color & 255) / 255, triangle[7])
                move(ctx, *triangle[:2])
                line(ctx, *triangle[2:4])
                line(ctx, *triangle[4:6])
                actions['close_path'](ctx)
                actions['fill'](ctx)
            actions['restore'](ctx)
        rgb(ctx, .67, .72, .8, 1)
        font(ctx, 12)
        move(ctx, 12, 261)
        text(ctx, b'Real Baltic Basic PSF axes; controlled phone sequence; original XML camera/colors.')
        move(ctx, 12, 280)
        text(ctx, b'CPU projection. Original GPU lighting/shadows are not emulated here.')
        destroy(ctx)
        assert status(surface) == 0
    surface = svg(str(directory / 'handoff.svg').encode(), width, height)
    draw(surface, 1)
    finish(surface)
    surface = image(0, width * 2, height * 2)
    draw(surface, 2)
    assert png(surface, str(directory / 'handoff.png').encode()) == 0
    finish(surface)
    page = '''<!doctype html><meta charset="utf-8"><title>PSF transition</title>
<style>body{background:#151820;color:#eef;font:16px system-ui;max-width:800px;margin:40px auto}canvas{width:656px;max-width:100%;background:#252930}input{width:656px;max-width:100%}button{font:inherit;padding:8px}p{line-height:1.5;color:#bdc7d8}</style>
<h1>PSF: рабочая геометрия и переход</h1><canvas id="view" width="656" height="362"></canvas><p><input id="seek" type="range" min="0" value="0"></p><button id="play">Пауза</button><p id="time"></p>
<p>Оси из Baltic Basic PSF; управляемая тестовая последовательность CarPlay. Камера, геометрия и цвета — из рабочего кода и штатного XML. Здесь CPU-проекция; оригинальная GPU-программа света и теней не исполняется.</p>
<script>const data=__DATA__,frames=data.frames,ctx=document.getElementById('view').getContext('2d'),seek=document.getElementById('seek');let index=0,playing=true,last=performance.now(),position=0;seek.max=frames.length-1;
function draw(){const f=frames[index];ctx.setTransform(2,0,0,2,0,0);ctx.globalAlpha=1;ctx.fillStyle='#252930';ctx.fillRect(0,0,328,181);ctx.save();ctx.beginPath();ctx.rect(59,27,210,153);ctx.clip();for(const t of f.triangles){ctx.globalAlpha=t[7];ctx.fillStyle='#'+t[6].toString(16).padStart(6,'0');ctx.beginPath();ctx.moveTo(t[0],t[1]);ctx.lineTo(t[2],t[3]);ctx.lineTo(t[4],t[5]);ctx.closePath();ctx.fill();}ctx.restore();seek.value=index;document.getElementById('time').textContent=f.stage+' · '+f.time.toFixed(2)+' с';}
seek.oninput=()=>{index=Number(seek.value);position=frames[index].time;draw();};document.getElementById('play').onclick=()=>{playing=!playing;document.getElementById('play').textContent=playing?'Пауза':'Продолжить';};
function tick(now){if(playing){position+=(now-last)/1000;if(position>frames.at(-1).time){position=0;index=0;}while(index+1<frames.length&&frames[index+1].time<=position)index++;draw();}last=now;requestAnimationFrame(tick);}draw();requestAnimationFrame(tick);</script>'''
    (directory / 'handoff.html').write_text(page.replace('__DATA__', json.dumps(data, separators=(',', ':'))))
    print(json.dumps(data['checks']))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    args = parser.parse_args()
    render(args.directory.resolve())


if __name__ == '__main__':
    main()
