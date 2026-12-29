#!/usr/bin/env python3
"""Interactive, trace-based DPGR replay. No simulator truth is fed back into decisions."""
import argparse
import colorsys
import csv
import gzip
import json
import math
import tkinter as tk
from bisect import bisect_right
from collections import Counter, defaultdict
from pathlib import Path
from tkinter import ttk

CANVAS_BG = '#142431'
GROUP_PALETTE = (
    '#4FD1C5', '#F6AD55', '#A78BFA', '#F687B3', '#63B3ED', '#9AE66E',
    '#F6E05E', '#FC8181', '#76E4B5', '#B794F4', '#F4A261', '#8DD3F0',
)


def blend(color, background=CANVAS_BG, amount=0.5):
    """Mix a line colour into the dark canvas without relying on Tk alpha."""
    a = tuple(int(color[i:i+2], 16) for i in (1, 3, 5))
    b = tuple(int(background[i:i+2], 16) for i in (1, 3, 5))
    return '#'+''.join(f'{round(x*amount+y*(1-amount)):02x}' for x,y in zip(a,b))


def read_csv(path):
    path = Path(path)
    if not path.exists() and path.with_name(path.name + '.gz').exists():
        path = path.with_name(path.name + '.gz')
    opener = gzip.open if path.suffix == '.gz' else open
    with opener(path, 'rt', newline='', encoding='utf-8') as stream:
        return list(csv.DictReader(stream))


class Replay:
    def __init__(self, prefix):
        self.prefix = str(prefix)
        config = Path(self.prefix + '-config.json')
        self.coverage_m = float(json.loads(config.read_text())['radio_range_m']) if config.exists() else 22.0
        self.motion = defaultdict(dict)
        self.state = defaultdict(dict)
        for row in read_csv(self.prefix + '-motion.csv'):
            self.motion[int(row['time_ms'])][int(row['robot_id'])] = row
        for row in read_csv(self.prefix + '-state.csv'):
            self.state[int(row['time_ms'])][int(row['robot_id'])] = row
        group_ids = {int(row['robot_id']) for snapshot in self.state.values()
                     for row in snapshot.values() if row['role'] == '1'}
        group_ids.update(int(row['go']) for snapshot in self.state.values()
                         for row in snapshot.values() if int(row['go']) >= 0)
        self.group_colors = {}
        for index, go in enumerate(sorted(group_ids)):
            if index < len(GROUP_PALETTE):
                self.group_colors[go] = GROUP_PALETTE[index]
            else:
                rgb = colorsys.hsv_to_rgb((index * 0.61803398875) % 1, 0.55, 0.96)
                self.group_colors[go] = '#'+''.join(f'{round(c*255):02x}' for c in rgb)
        self.motion_times = sorted(self.motion)
        self.state_times = sorted(self.state)
        if not self.motion_times or not self.state_times:
            raise ValueError('Trace motion/state rỗng; chạy với --phaseB=1')
        self.start = max(self.motion_times[0], self.state_times[0])
        self.end = self.motion_times[-1]
        self.jobs = read_csv(self.prefix + '-jobs.csv')
        self.events = read_csv(self.prefix + '-events.csv')
        self.packets = read_csv(self.prefix + '-packets.csv')
        self.events.sort(key=lambda r: int(r['time_ms']))
        self.packets.sort(key=lambda r: int(r['time_ms']))
        self.job_history = defaultdict(list)
        self.predictions = []
        for event in self.events:
            fields = dict(part.split('=', 1) for part in event['detail'].split(';')
                          if '=' in part)
            demand = fields.get('demand', fields.get('job'))
            if demand is not None:
                try:
                    self.job_history[int(demand)].append(event)
                except ValueError:
                    pass
            if event['event'] == 'U7_PREDICTION':
                try:
                    self.predictions.append((int(event['time_ms']),
                        int(fields['expires_ms']), int(event['peer']),
                        float(fields['x']), float(fields['y']),
                        float(fields['heading_deg']), int(fields['demand'])))
                except (KeyError, ValueError):
                    pass
        self.event_times = [int(r['time_ms']) for r in self.events]
        self.packet_times = [int(r['time_ms']) for r in self.packets]
        xs, ys = [], []
        for snapshot in self.motion.values():
            for row in snapshot.values():
                xs.extend((float(row['actual_x']), float(row['desired_x'])))
                ys.extend((float(row['actual_y']), float(row['desired_y'])))
        self.bounds = (min(xs)-3, max(xs)+3, min(ys)-3, max(ys)+3)

    def frame(self, t, link_window=700):
        mt = self.motion_times[max(0, bisect_right(self.motion_times, t)-1)]
        st = self.state_times[max(0, bisect_right(self.state_times, t)-1)]
        a = bisect_right(self.packet_times, t-link_window)
        b = bisect_right(self.packet_times, t)
        c = bisect_right(self.event_times, t-1800)
        d = bisect_right(self.event_times, t)
        active = []
        for j in self.jobs:
            release, deadline, received = (int(j[x]) for x in
                                           ('release_ms','deadline_ms','received_at_ms'))
            if release <= t <= deadline and (received < 0 or received > t):
                active.append(j)
        return self.motion[mt], self.state[st], active, self.packets[a:b], self.events[c:d]


class ReplayWindow:
    def __init__(self, replay, speed=1.0, coverage_m=None):
        self.data = replay
        self.coverage_m = replay.coverage_m if coverage_m is None else coverage_m
        self.root = tk.Tk()
        self.root.title('DPGR — phát lại mạng robot')
        self.root.geometry('1400x850')
        self.root.minsize(1000, 650)
        self.root.configure(bg='#101b25')
        self.t = replay.start
        self.speed = tk.StringVar(value=str(speed))
        self.playing = False
        self.selected = None
        self.show_group = tk.BooleanVar(value=True)
        self.show_coverage = tk.BooleanVar(value=True)
        self.show_radio = tk.BooleanVar(value=False)
        self.show_demand = tk.BooleanVar(value=True)
        self.show_goal = tk.BooleanVar(value=True)
        self.show_prediction = tk.BooleanVar(value=True)
        self.show_sd = tk.BooleanVar(value=False)
        self.show_ids = tk.BooleanVar(value=True)
        self.node_points = {}
        self._build()
        self.draw()
        self.root.after(50, self.tick)

    def _build(self):
        top = ttk.Frame(self.root, padding=8)
        top.pack(fill='x')
        self.play_button = ttk.Button(top, text='▶ Phát', command=self.toggle)
        self.play_button.pack(side='left')
        ttk.Button(top, text='◀ 0,1 s', command=lambda: self.step(-100)).pack(side='left', padx=3)
        ttk.Button(top, text='0,1 s ▶', command=lambda: self.step(100)).pack(side='left')
        ttk.Label(top, text='Tốc độ').pack(side='left', padx=(14, 3))
        ttk.Combobox(top, textvariable=self.speed, values=('0.25','0.5','1.0','2.0','4.0','8.0'), width=5, state='readonly').pack(side='left')
        self.clock = ttk.Label(top, text='', width=19)
        self.clock.pack(side='left', padx=12)
        self.slider = tk.Scale(top, from_=self.data.start, to=self.data.end, resolution=100,
                               orient='horizontal', showvalue=False, command=self.seek,
                               bg='#101b25', fg='#e5edf4', troughcolor='#365b70',
                               highlightthickness=0)
        self.slider.pack(side='left', fill='x', expand=True)
        self.slider.set(self.t)
        layers = ttk.Frame(self.root, padding=(8, 0, 8, 6))
        layers.pack(fill='x')
        for label, var in [('Vùng phủ GO',self.show_coverage),('Cụm',self.show_group),('Gói RX',self.show_radio),
                           ('SD GO–GO',self.show_sd),
                           ('Nhu cầu dữ liệu',self.show_demand),
                           ('Dự báo còn hạn',self.show_prediction),
                           ('Mục tiêu di chuyển',self.show_goal),('ID',self.show_ids)]:
            ttk.Checkbutton(layers, text=label, variable=var, command=self.draw).pack(side='left', padx=8)
        body = ttk.Frame(self.root)
        body.pack(fill='both', expand=True)
        self.canvas = tk.Canvas(body, bg=CANVAS_BG, highlightthickness=0)
        self.canvas.pack(side='left', fill='both', expand=True)
        self.canvas.bind('<Configure>', lambda _: self.draw())
        self.canvas.bind('<Button-1>', self.pick)
        side = ttk.Frame(body, width=330, padding=10)
        side.pack(side='right', fill='y')
        side.pack_propagate(False)
        ttk.Label(side, text='TRẠNG THÁI', font=('Sans', 11, 'bold')).pack(anchor='w')
        self.info = tk.Text(side, height=11, width=42, bg='#172b37', fg='#e7edf2',
                            relief='flat', wrap='word')
        self.info.pack(fill='x', pady=5)
        ttk.Label(side, text='SỰ KIỆN GẦN ĐÂY', font=('Sans', 11, 'bold')).pack(anchor='w', pady=(8,0))
        self.events_box = tk.Text(side, height=13, width=42, bg='#172b37', fg='#dce5ea',
                                  relief='flat', wrap='word')
        self.events_box.pack(fill='both', expand=True, pady=5)
        ttk.Label(side, text='■ GO  ● Client  ◆ đang chuyển  ✕ mất cụm\n'
                              'Màu robot = cụm hiện tại (xem chú giải trên bản đồ)\n'
                              'Vùng phủ nhạt: bán kính mô hình quanh GO\n'
                              'Nét liền màu cụm: Client–GO  Tím/xanh lá: RX control/data\n'
                              'Cam nét đứt có mũi tên: nhu cầu dữ liệu\n'
                              'S/D/R: nguồn/đích/relay của nhu cầu đang mở\n'
                              'Vòng chấm: vị trí/hướng dự báo còn hạn\n'
                              'Xám nét đứt có mũi tên: mục tiêu di chuyển hiện tại',
                  justify='left').pack(anchor='w', pady=5)
        self.canvas.tag_lower('all')

    def seek(self, value):
        self.t = int(float(value))
        self.draw()

    def step(self, delta):
        self.playing = False
        self.play_button.configure(text='▶ Phát')
        self.t = min(self.data.end, max(self.data.start, self.t+delta))
        self.slider.set(self.t)

    def toggle(self):
        if self.t >= self.data.end:
            self.t = self.data.start
            self.slider.set(self.t)
        self.playing = not self.playing
        self.play_button.configure(text='⏸ Tạm dừng' if self.playing else '▶ Phát')

    def tick(self):
        if self.playing:
            try:
                factor = float(self.speed.get())
            except ValueError:
                factor = 1.0
            self.t = min(self.data.end, self.t + max(10, round(50*factor/10)*10))
            self.slider.set(self.t)
            if self.t >= self.data.end:
                self.playing = False
                self.play_button.configure(text='▶ Phát')
        self.root.after(50, self.tick)

    def xy(self, row):
        return float(row['actual_x']), float(row['actual_y'])

    def pick(self, event):
        nearest = [(math.hypot(event.x-x,event.y-y), node) for node,(x,y) in self.node_points.items()]
        if nearest:
            distance, node = min(nearest)
            self.selected = node if distance < 22 else None
            self.draw()

    @staticmethod
    def put(box, value):
        box.configure(state='normal')
        box.delete('1.0','end')
        box.insert('1.0', value)
        box.configure(state='disabled')

    def draw(self):
        if not hasattr(self, 'canvas'):
            return
        cv = self.canvas
        cv.delete('all')
        w, h = max(cv.winfo_width(), 300), max(cv.winfo_height(), 300)
        motion, states, jobs, packets, events = self.data.frame(self.t)
        lo, hi, bottom, top = self.data.bounds
        scale = min((w-90)/max(hi-lo,1), (h-90)/max(top-bottom,1))
        left = (w-(hi-lo)*scale)/2
        upper = (h-(top-bottom)*scale)/2
        def project(x,y):
            return left+(x-lo)*scale, upper+(top-y)*scale
        points = {i: project(*self.xy(row)) for i,row in motion.items()}
        self.node_points = points
        for x in range(math.ceil(lo/5)*5, math.floor(hi/5)*5+1, 5):
            a,b=project(x,bottom); c,d=project(x,top)
            cv.create_line(a,b,c,d,fill='#213745')
            cv.create_text(a+2,h-10,text=str(x),fill='#6c8694',anchor='sw',font=('Sans',8))
        for y in range(math.ceil(bottom/5)*5, math.floor(top/5)*5+1, 5):
            a,b=project(lo,y); c,d=project(hi,y)
            cv.create_line(a,b,c,d,fill='#213745')
            cv.create_text(6,b,text=str(y),fill='#6c8694',anchor='w',font=('Sans',8))
        if self.show_coverage.get():
            radius=self.coverage_m*scale
            for i,row in states.items():
                if row['role']!='1' or i not in points:
                    continue
                x,y=points[i]
                base=self.data.group_colors.get(i,'#a8bdc8')
                cv.create_oval(x-radius,y-radius,x+radius,y+radius,
                               fill='',outline=blend(base,amount=0.55),width=1,dash=(5,7))
        if self.show_group.get():
            for i,row in states.items():
                go=int(row['go'])
                if int(row['role'])==0 and go in points and i in points:
                    base=self.data.group_colors.get(go,'#7793a3')
                    cv.create_line(*points[i],*points[go],fill=blend(base,amount=0.42),width=1)
        radio_pairs={}
        if self.show_radio.get() or self.show_sd.get():
            for p in packets:
                if p['event']!='RX':
                    continue
                is_sd=p['type'] in ('GS','TRANSFER_REQUEST','TRANSFER_RESPONSE')
                if is_sd and not self.show_sd.get():
                    continue
                if not is_sd and not self.show_radio.get():
                    continue
                try:
                    src,dst=int(p['from']),int(p['to'])
                except ValueError:
                    continue
                if src in points and dst in points and src!=dst:
                    radio_pairs[(min(src,dst),max(src,dst),'sd' if is_sd else p['plane'])]=p
            for (src,dst,plane),_ in radio_pairs.items():
                cv.create_line(*points[src],*points[dst],
                               fill=('#d39aec' if plane=='sd' else
                                     '#9273b8' if plane=='control' else '#4cb09d'),
                               width=1,dash=(2,3) if plane=='sd' else
                               (4,4) if plane=='control' else None)
        if self.show_prediction.get():
            for observed,expires,node,px,py,heading,demand_id in self.data.predictions:
                if not observed<=self.t<=expires or node not in points:
                    continue
                x,y=project(px,py)
                color=blend('#b7ebee',amount=.62)
                cv.create_line(*points[node],x,y,fill=color,width=1,dash=(2,5),arrow='last')
                cv.create_oval(x-4,y-4,x+4,y+4,fill='',outline=color,width=1)
                length=11
                rad=math.radians(heading)
                cv.create_line(x,y,x+length*math.cos(rad),y-length*math.sin(rad),
                               fill=color,width=1,arrow='last')
        demand=Counter()
        for j in jobs:
            demand[(int(j['src']),int(j['dst']))]+=1
        if self.show_demand.get():
            for (src,dst),count in demand.items():
                if src not in points or dst not in points:
                    continue
                x1,y1=points[src];x2,y2=points[dst]
                length=max(math.hypot(x2-x1,y2-y1),1)
                offset=8
                nx,ny=-(y2-y1)*offset/length,(x2-x1)*offset/length
                cv.create_line(x1+nx,y1+ny,x2+nx,y2+ny,
                               fill=blend('#f4b35e',amount=0.63),width=1,
                               dash=(3,5),arrow='last',arrowshape=(8,9,3))
                if count>1:
                    cv.create_text((x1+x2)/2+nx,(y1+y2)/2+ny-8,text=str(count),fill='#a78d78',
                                   font=('Sans',8))
        if self.show_goal.get():
            for i,row in motion.items():
                if i not in points or row['active']!='1':
                    continue
                gx,gy=project(float(row['desired_x']),float(row['desired_y']))
                cv.create_line(*points[i],gx,gy,fill='#8195a2',width=1,dash=(4,5),arrow='last')
                cv.create_oval(gx-2,gy-2,gx+2,gy+2,outline='#aebfc9')
        job_labels=defaultdict(set)
        job_phases=[]
        for job in jobs:
            job_id=int(job['job_id'])
            history=[e for e in self.data.job_history.get(job_id,())
                     if int(e['time_ms'])<=self.t]
            accepted=[e for e in history if e['event']=='U3_ACCEPTED']
            job_labels[int(job['src'])].add('S')
            job_labels[int(job['dst'])].add('D')
            if accepted:
                fields=dict(part.split('=',1) for part in accepted[-1]['detail'].split(';')
                            if '=' in part)
                if fields.get('case')=='4':
                    job_labels[int(accepted[-1]['peer'])].add('R')
            names={e['event'] for e in history}
            if 'U5_DELIVERY_START' in names: phase='relay giao ảnh'
            elif 'DETACH' in names: phase='đang gia nhập'
            elif 'U5_CUSTODY_ACK' in names: phase='relay đã giữ ảnh'
            elif 'U5_CUSTODY_START' in names: phase='đang chuyển custody'
            elif 'U3_ACCEPTED' in names: phase='đã chấp nhận SD'
            elif 'U3_RESPONSE_HOLD_RX' in names or 'U4_HOLD' in names or 'U2_HOLD' in names:
                phase='HOLD / chờ cơ hội'
            else: phase='đang xét'
            job_phases.append(f"{job_id}: {phase}")
        for i,(x,y) in points.items():
            s=states.get(i,{})
            role=int(s.get('role','-1'))
            go=int(s.get('go','-1'))
            color=self.data.group_colors.get(go,'#f0b66b' if role==2 else '#ef6e72')
            r=10 if role==1 else 8
            outline='#ffffff' if i==self.selected else '#0b1720'
            width=2.5 if i==self.selected else 1
            if role==1:
                cv.create_rectangle(x-r,y-r,x+r,y+r,fill=color,outline=outline,width=width)
            elif role==0:
                cv.create_oval(x-r,y-r,x+r,y+r,fill=color,outline=outline,width=width)
            else:
                cv.create_polygon(x,y-r-1,x+r+1,y,x,y+r+1,x-r-1,y,fill=color,
                                  outline=outline,width=width)
                if role==3:
                    cv.create_line(x-3,y-3,x+3,y+3,fill='#142431',width=1.5)
                    cv.create_line(x+3,y-3,x-3,y+3,fill='#142431',width=1.5)
            if self.show_ids.get():
                cv.create_text(x+r+4,y-8,text=str(i),fill='#f5f8fb',anchor='w',font=('Sans',10,'bold'))
            if i in job_labels:
                label='/'.join(sorted(job_labels[i]))
                cv.create_text(x,y-r-11,text=label,fill='#fff1bd',
                               font=('Sans',10,'bold'))
        active_groups=sorted(i for i,s in states.items() if s['role']=='1')
        for index,go in enumerate(active_groups):
            x=14+(index%10)*82
            y=15+(index//10)*21
            color=self.data.group_colors.get(go,'#a8bdc8')
            cv.create_rectangle(x,y-6,x+11,y+5,fill=color,outline='#0b1720')
            cv.create_text(x+16,y,text=f'GO {go}',fill='#d8e6ed',anchor='w',font=('Sans',9))
        self.clock.configure(text=f'{self.t/1000:.1f} / {self.data.end/1000:.1f} s')
        roles=Counter(int(s['role']) for s in states.values())
        summary=(f'Robot: {len(points)}   GO: {roles[1]}   Client: {roles[0]}   Khác: {len(points)-roles[1]-roles[0]}\n'
                 f'Nhu cầu chưa nhận đủ, còn hạn: {len(jobs)}   Cặp nhu cầu: {len(demand)}\n'
                 f'Cạnh RX quan sát trong 0,7 s: {len(radio_pairs)}\n')
        if job_phases:
            summary+='Nhu cầu: '+', '.join(job_phases[:7])+'\n'
        if self.selected is not None:
            i=self.selected
            s=states.get(i,{})
            m=motion.get(i,{})
            related=[j for j in jobs if int(j['src'])==i or int(j['dst'])==i]
            summary+=(f'\nRobot {i}: vai trò {s.get("role","?")}, GO {s.get("go","?")}, '
                      f'epoch {s.get("epoch","?")}\n'
                      f'Vị trí: ({m.get("actual_x","?")}, {m.get("actual_y","?")})\n'
                      f'Đích: ({m.get("desired_x","?")}, {m.get("desired_y","?")})\n'
                      f'Queue: {s.get("queue_bytes","?")} B; job liên quan: {len(related)}\n'
                      f'Roster: {s.get("roster","")}')
        summary+='\nCạnh RX là gói nhận thành công, không phải vùng phủ lý thuyết.'
        self.put(self.info,summary)
        recent='\n'.join(f'{e["time_ms"]}  {e["event"]}  {e["node"]}→{e["peer"]}  {e["detail"][:80]}'
                         for e in events[-35:] if self.selected is None or
                         e['node']==str(self.selected) or e['peer']==str(self.selected))
        self.put(self.events_box,recent or '(không có sự kiện trong 1,8 s)')

    def run(self):
        self.root.mainloop()


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('prefix',type=Path,help='đường dẫn prefix output, không kèm -motion.csv')
    p.add_argument('--speed',type=float,default=1.0)
    p.add_argument('--range-m',type=float,
                   help='ghi đè bán kính vùng phủ GO (m); mặc định đọc từ config của run')
    p.add_argument('--validate',action='store_true',help='đọc và kiểm tra trace, không mở GUI')
    a=p.parse_args()
    if a.range_m is not None and a.range_m<=0:
        p.error('--range-m phải > 0')
    data=Replay(a.prefix)
    if a.validate:
        motion,states,jobs,packets,events=data.frame((data.start+data.end)//2)
        print(f'OK: {len(motion)} robot, {len(data.jobs)} jobs, {len(data.packets)} packets, '
              f'{len(data.events)} events, {data.start/1000:.1f}–{data.end/1000:.1f} s; '
              f'mid-frame {len(states)} states/{len(jobs)} active jobs/{len(packets)} recent packets')
    else:
        ReplayWindow(data,a.speed,a.range_m).run()


if __name__=='__main__':
    main()
