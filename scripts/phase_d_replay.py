#!/usr/bin/env python3
"""Create an offline, filterable HTML replay from simulation CSV, never from input truth."""
import argparse
import json
from collections import defaultdict
from pathlib import Path

from phase_d_audit import rows


def main():
    p=argparse.ArgumentParser()
    p.add_argument('prefix',type=Path)
    p.add_argument('--out',type=Path)
    p.add_argument('--window',action='store_true',help='open interactive Tkinter replay instead of exporting HTML')
    p.add_argument('--speed',type=float,default=1.0,help='initial window playback speed')
    p.add_argument('--range-m',type=float,help='override GO coverage radius in metres for window replay')
    a=p.parse_args()
    if a.window:
        if a.range_m is not None and a.range_m<=0:
            p.error('--range-m must be > 0')
        from replay_window import Replay, ReplayWindow
        ReplayWindow(Replay(a.prefix),a.speed,a.range_m).run()
        return
    prefix=str(a.prefix)
    out=a.out or Path(prefix+'-replay.html')
    states=defaultdict(list)
    for row in rows(prefix+'-state.csv'):
        states[int(row['time_ms'])].append(row)
    motion=defaultdict(dict)
    for row in rows(prefix+'-motion.csv'):
        t=int(row['time_ms'])
        if t%1000<100:
            motion[t//1000][row['robot_id']]=row
    events=defaultdict(list)
    history=defaultdict(list)
    predictions=[]
    for row in rows(prefix+'-events.csv'):
        events[int(row['time_ms'])//1000].append(row)
        fields=dict(part.split('=',1) for part in row['detail'].split(';') if '=' in part)
        demand=fields.get('demand',fields.get('job'))
        if demand is not None and row['event'] in (
                'U3_ACCEPTED','U5_CUSTODY_START','U5_CUSTODY_ACK',
                'DETACH','U5_DELIVERY_START','U2_HOLD','U3_RESPONSE_HOLD_RX','U4_HOLD'):
            history[demand].append({'time_ms':int(row['time_ms']),
                                    'event':row['event'],'peer':row['peer'],
                                    'case':fields.get('case')})
        if row['event']=='U7_PREDICTION':
            try:
                predictions.append({'time_ms':int(row['time_ms']),
                    'expires_ms':int(fields['expires_ms']), 'robot_id':int(row['peer']),
                    'x':float(fields['x']),'y':float(fields['y']),
                    'heading_deg':float(fields['heading_deg'])})
            except (KeyError,ValueError):
                pass
    packets=defaultdict(list)
    for row in rows(prefix+'-packets.csv'):
        if row['event'] in ('TX','RX'):
            sec=int(row['time_ms'])//1000
            if len(packets[sec])<180:
                packets[sec].append(row)
    jobs=rows(prefix+'-jobs.csv')
    frames=[]
    for time, snapshot in sorted(states.items()):
        sec=time//1000
        frame={'t':time,'nodes':[],
               'events':events.get(sec,[]),'packets':packets.get(sec,[])}
        for row in snapshot:
            m=motion.get(sec,{}).get(row['robot_id']) or motion.get(sec-1,{}).get(row['robot_id'])
            node=dict(row)
            if m:
                node.update({x:m[x] for x in ('actual_x','actual_y','desired_x','desired_y')})
            frame['nodes'].append(node)
        frames.append(frame)
    payload=json.dumps({'frames':frames,'jobs':jobs,'history':history,
                        'predictions':predictions},separators=(',',':')).replace('<','\\u003c')
    html=r'''<!doctype html><html lang="vi"><meta charset="utf-8"><title>DPGR U7 replay</title>
<style>body{font:14px system-ui;background:#101820;color:#e8eef2;margin:20px}button,input{font:inherit}canvas{background:#172631;border:1px solid #426075;width:100%;max-width:1100px}header{display:flex;gap:12px;align-items:center;flex-wrap:wrap}#log{height:210px;overflow:auto;background:#172631;padding:10px;white-space:pre-wrap}#jobs{min-height:40px}.legend{margin:8px 0;color:#b5c9d5}input[type=range]{width:min(480px,50vw)}</style>
<header><button id="prev">◀</button><button id="play">▶</button><button id="next">▶|</button><input id="slider" type="range" min="0" value="0"><b id="clock"></b><label>Robot <input id="node" size="4"></label><label>Gói/job <input id="flow" size="8"></label><label><input id="control" type="checkbox" checked>control</label><label><input id="data" type="checkbox" checked>data</label><label><input id="sd" type="checkbox">SD</label><label><input id="prediction" type="checkbox" checked>dự báo</label></header>
<div class="legend">GO: hình vuông · Client: hình tròn · mất cụm/chuyển: hình thoi · S/D/R: nguồn/đích/relay · nét liền: cụm · cam đứt: nhu cầu · tím chấm: SD nhận · xanh chấm: vị trí và hướng dự báo còn hạn. Roster/epoch/queue là truth chỉ để debug.</div>
<canvas id="view" width="1100" height="630"></canvas><p id="stats"></p><div id="jobs"></div><div id="log"></div><small>Trace từ CSV; giao diện giới hạn 180 packet/giây, CSV gốc không cắt.</small>
<script>
const D=PAYLOAD,F=D.frames,cv=document.getElementById('view'),ctx=cv.getContext('2d');
const slider=document.getElementById('slider');slider.max=Math.max(0,F.length-1);
const palette=['#4fd1c5','#f6ad55','#a78bfa','#f687b3','#63b3ed','#9ae66e','#f6e05e','#fc8181'];
const color=go=>palette[Math.abs(+go)%palette.length];let timer=null;
function draw(){
 const f=F[+slider.value];if(!f)return;const t=+f.t;
 document.getElementById('clock').textContent=(t/1000).toFixed(1)+' s';ctx.clearRect(0,0,cv.width,cv.height);
 const ns=f.nodes.filter(x=>x.actual_x!==undefined),xs=ns.map(x=>+x.actual_x),ys=ns.map(x=>+x.actual_y);
 const lo=Math.min(...xs,0)-8,hi=Math.max(...xs,1)+8,by=Math.min(...ys,0)-8,top=Math.max(...ys,1)+8;
 const sc=Math.min(950/(hi-lo),500/(top-by)),project=(x,y)=>[70+(+x-lo)*sc,50+(top-(+y))*sc];
 const point=x=>project(x.actual_x,x.actual_y),map=Object.fromEntries(ns.map(x=>[x.robot_id,x]));
 const nf=document.getElementById('node').value.trim(),ff=document.getElementById('flow').value.trim();
 const active=D.jobs.filter(j=>+j.release_ms<=t&&+j.deadline_ms>=t&&(+j.received_at_ms<0||+j.received_at_ms>t)&&(!nf||j.src===nf||j.dst===nf)&&(!ff||j.job_id.includes(ff)));
 for(const x of ns){if(+x.role!==0||!map[x.go])continue;ctx.strokeStyle=color(x.go);ctx.globalAlpha=.3;ctx.lineWidth=1;ctx.beginPath();ctx.moveTo(...point(x));ctx.lineTo(...point(map[x.go]));ctx.stroke();ctx.globalAlpha=1}
 for(const j of active){if(!map[j.src]||!map[j.dst])continue;ctx.setLineDash([3,5]);ctx.strokeStyle='#c99160';ctx.globalAlpha=.65;ctx.beginPath();ctx.moveTo(...point(map[j.src]));ctx.lineTo(...point(map[j.dst]));ctx.stroke();ctx.globalAlpha=1;ctx.setLineDash([])}
 for(const p of f.packets){if(p.event!=='RX'||(nf&&p.from!==nf&&p.to!==nf)||(ff&&!`${p.type} ${p.msg_id}`.includes(ff)))continue;
  const sd=['GS','TRANSFER_REQUEST','TRANSFER_RESPONSE'].includes(p.type);
  if(sd&&!document.getElementById('sd').checked)continue;
  if(!sd&&p.plane==='control'&&!document.getElementById('control').checked)continue;
  if(!sd&&p.plane==='data'&&!document.getElementById('data').checked)continue;
  if(!map[p.from]||!map[p.to])continue;ctx.strokeStyle=sd?'#d39aec':p.plane==='control'?'#9273b8':'#54d1b2';ctx.globalAlpha=.5;ctx.setLineDash(sd?[2,3]:[4,4]);ctx.beginPath();ctx.moveTo(...point(map[p.from]));ctx.lineTo(...point(map[p.to]));ctx.stroke();ctx.globalAlpha=1;ctx.setLineDash([])}
 if(document.getElementById('prediction').checked)for(const p of D.predictions){if(p.time_ms>t||p.expires_ms<t||!map[p.robot_id])continue;
  const [x,y]=project(p.x,p.y),rad=p.heading_deg*Math.PI/180;ctx.strokeStyle='#a7e3e5';ctx.globalAlpha=.7;ctx.setLineDash([2,4]);ctx.beginPath();ctx.moveTo(...point(map[p.robot_id]));ctx.lineTo(x,y);ctx.stroke();ctx.setLineDash([]);ctx.beginPath();ctx.arc(x,y,4,0,7);ctx.stroke();ctx.beginPath();ctx.moveTo(x,y);ctx.lineTo(x+10*Math.cos(rad),y-10*Math.sin(rad));ctx.stroke();ctx.globalAlpha=1}
 const labels={},jobText=[];
 for(const j of active){(labels[j.src]??=[]).push('S');(labels[j.dst]??=[]).push('D');
  const h=(D.history[j.job_id]||[]).filter(e=>e.time_ms<=t),accepted=h.filter(e=>e.event==='U3_ACCEPTED').at(-1);
  if(accepted?.case==='4')(labels[accepted.peer]??=[]).push('R');
  const names=new Set(h.map(e=>e.event));let phase=names.has('U5_DELIVERY_START')?'relay giao ảnh':names.has('DETACH')?'đang gia nhập':names.has('U5_CUSTODY_ACK')?'relay giữ ảnh':names.has('U5_CUSTODY_START')?'đang chuyển custody':accepted?'SD đã chấp nhận':names.has('U4_HOLD')||names.has('U3_RESPONSE_HOLD_RX')||names.has('U2_HOLD')?'HOLD':'đang xét';
  jobText.push(`job ${j.job_id}: ${j.src}→${j.dst}, ${j.bytes} B · ${phase}`)}
 for(const x of ns){if(nf&&x.robot_id!==nf)continue;const [px,py]=point(x),role=+x.role,r=role===1?10:8;
  ctx.fillStyle=role===3?'#ee7979':color(x.go);ctx.strokeStyle='#0b1720';ctx.lineWidth=1;
  if(role===1){ctx.fillRect(px-r,py-r,2*r,2*r)}else if(role===0){ctx.beginPath();ctx.arc(px,py,r,0,7);ctx.fill()}
  else{ctx.beginPath();ctx.moveTo(px,py-r);ctx.lineTo(px+r,py);ctx.lineTo(px,py+r);ctx.lineTo(px-r,py);ctx.closePath();ctx.fill()}
  ctx.fillStyle='#fff';ctx.font='bold 12px system-ui';ctx.fillText(x.robot_id,px+12,py-7);
  if(labels[x.robot_id])ctx.fillText([...new Set(labels[x.robot_id])].join('/'),px,py-r-8);
  if(x.desired_x!==undefined){ctx.strokeStyle='#758994';ctx.setLineDash([3,5]);ctx.beginPath();ctx.moveTo(px,py);ctx.lineTo(...project(x.desired_x,x.desired_y));ctx.stroke();ctx.setLineDash([])}}
 const relevant=f.events.filter(e=>!nf||e.node===nf||e.peer===nf),pk=f.packets.filter(e=>(!nf||e.from===nf||e.to===nf)&&(!ff||`${e.type} ${e.msg_id}`.includes(ff)));
 document.getElementById('stats').textContent=`${ns.length} robot · ${active.length} nhu cầu đang mở · ${relevant.length} event · ${pk.length} packet hiển thị`;
 document.getElementById('jobs').textContent=jobText.slice(0,25).join(' · ');
 document.getElementById('log').textContent=relevant.slice(-80).map(e=>`${e.time_ms} ${e.event} ${e.node}→${e.peer} ${e.detail}`).join('\n')+'\n'+pk.slice(-60).map(e=>`${e.time_ms} ${e.event} ${e.from}→${e.to} ${e.type} ${e.reason}`).join('\n');
}
slider.oninput=draw;for(const id of ['node','flow','control','data','sd','prediction'])document.getElementById(id).oninput=draw;
document.getElementById('prev').onclick=()=>{slider.value=Math.max(0,+slider.value-1);draw()};
document.getElementById('next').onclick=()=>{slider.value=Math.min(F.length-1,+slider.value+1);draw()};
document.getElementById('play').onclick=()=>{if(timer){clearInterval(timer);timer=null;document.getElementById('play').textContent='▶'}else{timer=setInterval(()=>{slider.value=(+slider.value+1)%F.length;draw()},140);document.getElementById('play').textContent='⏸'}};draw();
</script></html>'''.replace('PAYLOAD',payload)
    out.write_text(html)
    print(out)


if __name__=='__main__':main()
