#!/usr/bin/env python3
"""
Publication-quality visualization for RT-LEX Microbenchmarks.
Clean Line Charts with Strict Sequential Gradient Palette.
Features: BOLD and ENLARGED fonts everywhere.
"""

import argparse
import os
import re
import numpy as np
import pandas as pd
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import matplotlib.ticker as mticker
import matplotlib.patheffects as pe

# ════════════════════════════════════════════════════════════════
#  Global Style & Strict Sequential Gradient Palette
# ════════════════════════════════════════════════════════════════

USER_PALETTE = ['#2B4552', '#357170', '#409C8C', '#8DAF7F', '#DBE9B9', '#FCECBA', '#EACA8B', '#ECA467', '#DE7356', '#BA5944', '#92130D']

ENGINE_ORDER = ['mcap', 'rosbag', 'sqlite', 'rocksdb', 'rosfs', 'rtlex']

GRADIENT_COLORS = [
    USER_PALETTE[0],  # #2B4552
    USER_PALETTE[2],  # #409C8C
    USER_PALETTE[4],  # #DBE9B9
    USER_PALETTE[6],  # #EACA8B
    USER_PALETTE[8],  # #DE7356
    USER_PALETTE[10]  # #92130D (RT-LEX)
]

ENGINE_MARKERS = {
    'mcap':    'o', 
    'rosbag':  's', 
    'sqlite':  '^', 
    'rocksdb': 'v', 
    'rosfs':   'D', 
    'rtlex':   '*'  
}

COL_W = 3.45
COL_H = 2.20

plt.rcParams.update({
    'font.family':        'serif',
    'font.serif':         ['Times New Roman', 'Times', 'DejaVu Serif'],
    'mathtext.fontset':   'stix',
    'font.weight':        'bold',       # [新增] 全局加粗
    'axes.labelweight':   'bold',       # [新增] 轴标签加粗
    'axes.titleweight':   'bold',       # [新增] 标题加粗
    'font.size':          24,           # 再次放大
    'axes.labelsize':     26,           # 再次放大
    'axes.titlesize':     26,           # 再次放大
    'xtick.labelsize':    22,           # 再次放大
    'ytick.labelsize':    22,           # 再次放大
    'legend.fontsize':    22,           # 再次放大
    'legend.frameon':     False,
    'axes.linewidth':     1.5,          # 加粗轴线
    'xtick.major.width':  1.5,          # 加粗刻度
    'ytick.major.width':  1.5,
    'xtick.major.size':   6,
    'ytick.major.size':   6,
    'xtick.direction':    'in',
    'ytick.direction':    'in',
    'axes.grid':          True,
    'grid.alpha':         0.3,
    'grid.linestyle':     '--',
    'axes.spines.top':    False,
    'axes.spines.right':  False,
    'lines.linewidth':    3.5,          # 加粗数据线
    'lines.markersize':   12,           # 放大标记点
    'savefig.dpi':        300,
    'savefig.bbox':       'tight',
    'savefig.pad_inches': 0.1, 
})

def _save(fig, fig_dir, name, extra_artists=None):
    bbox_extra = extra_artists if extra_artists else []
    fig.savefig(os.path.join(fig_dir, f'{name}.pdf'), bbox_extra_artists=bbox_extra, bbox_inches='tight')
    plt.close(fig)
    print(f'  saved {name}.pdf')

def _read_csv(path):
    if not os.path.exists(path): return None
    return pd.read_csv(path)

def get_engine_idx(engine_str):
    eng_lower = str(engine_str).lower()
    for i, eng in enumerate(ENGINE_ORDER):
        if eng in eng_lower: return i
    return 99

def get_color(engine):
    idx = get_engine_idx(engine)
    if idx < len(GRADIENT_COLORS): return GRADIENT_COLORS[idx]
    return '#888888'

def get_marker(engine):
    for k, v in ENGINE_MARKERS.items():
        if k in str(engine).lower(): return v
    return 'o'

def clean_engine_name(engine):
    mapping = {'rosfs': 'rosfs', 'rtlex': 'RT-LEX', 'rocksdb': 'RocksDB', 'sqlite': 'SQLite', 'rosbag': 'rosbag', 'mcap': 'MCAP'}
    for k, v in mapping.items():
        if k in str(engine).lower(): return v
    return str(engine)

def parse_threads(op):
    m = re.search(r'(?:T|R)(\d+)$', str(op))
    return int(m.group(1)) if m else None

# ════════════════════════════════════════════════════════════════
#  Fig 1: Offline Read 2x3 Grid
# ════════════════════════════════════════════════════════════════
def plot_offline_read(df, fig_dir):
    df_read = df[df['Operation'].str.contains('ReadOnly', case=False)].copy()
    if df_read.empty: return

    df_read['Threads'] = df_read['Operation'].apply(parse_threads)
    df_read = df_read.dropna(subset=['Threads'])
    
    def clean_wl(w):
        if 'LoopClosure' in str(w): return 'Loop Closure'
        if 'RecentWindow' in str(w): return 'Recent Window'
        if 'RandomRange' in str(w): return 'Random Range'
        return str(w)
    df_read['Clean_WL'] = df_read['WorkloadType'].apply(clean_wl)
    
    agg = df_read.groupby(['Engine', 'Clean_WL', 'Threads']).agg(
        IOPS_mean=('IOPS', 'mean'), Lat_mean=('Lat_Avg(us)', 'mean')
    ).reset_index().fillna(0)
    
    workloads = ['Loop Closure', 'Recent Window', 'Random Range']
    engines_in_data = agg['Engine'].unique()
    engines = sorted(engines_in_data, key=get_engine_idx)
    
    fig, axes = plt.subplots(2, 3, figsize=(COL_W * 4.5, COL_H * 3.2), sharex=True)
    # 增加间距以容纳加粗的大字体
    fig.subplots_adjust(hspace=0.35, wspace=0.45, bottom=0.18)
    
    thread_ticks = sorted(agg['Threads'].unique())

    for j, wl in enumerate(workloads):
        ax_iops = axes[0, j]
        ax_lat = axes[1, j]
        # 极大的加粗标题
        ax_iops.set_title(wl, fontsize=28, fontweight='bold', pad=12)
        
        for eng in engines:
            sub = agg[(agg['Engine'] == eng) & (agg['Clean_WL'] == wl)].sort_values('Threads')
            if sub.empty: continue
                
            color = get_color(eng)
            marker = get_marker(eng)
            label = clean_engine_name(eng)
            x = sub['Threads'].values
            
            y_iops = sub['IOPS_mean'].values
            ax_iops.plot(x, y_iops, color=color, marker=marker, label=label, zorder=4)
            
            y_lat = sub['Lat_mean'].values
            ax_lat.plot(x, y_lat, color=color, marker=marker, label=label, zorder=4)

        ax_lat.set_yscale('log')
        ax_iops.set_xticks(thread_ticks)
        ax_lat.set_xticks(thread_ticks)
        ax_lat.set_xticklabels(thread_ticks, fontweight='bold')
        
        ax_lat.set_xlabel('Read Threads', fontsize=26, fontweight='bold')

        if j == 0:
            ax_iops.set_ylabel('Read IOPS', fontsize=26, fontweight='bold')
            ax_lat.set_ylabel('Latency (μs)', fontsize=26, fontweight='bold')

    handles, labels = axes[0, 0].get_legend_handles_labels()
    handles, labels = handles[::-1], labels[::-1]
    leg = fig.legend(handles, labels, loc='upper center', bbox_to_anchor=(0.5, 1.12), ncol=len(engines), columnspacing=1.0)
    for text in leg.get_texts(): text.set_weight('bold')
    
    _save(fig, fig_dir, 'fig1_micro_offline_read_lines', extra_artists=(leg,))

# ════════════════════════════════════════════════════════════════
#  Shared Data Extractor (修正版：保留 WorkloadType)
# ════════════════════════════════════════════════════════════════
def get_mixed_agg_data(df):
    df_mixed = df[df['Operation'].str.contains('Mixed', case=False)].copy()
    if df_mixed.empty: return None

    df_mixed['Threads'] = df_mixed['Operation'].apply(parse_threads)
    df_mixed = df_mixed.dropna(subset=['Threads'])

    def clean_wl(w):
        if 'LoopClosure' in str(w): return 'Loop Closure'
        if 'RecentWindow' in str(w): return 'Recent Window'
        if 'RandomRange' in str(w): return 'Random Range'
        return str(w)
    df_mixed['Clean_WL'] = df_mixed['WorkloadType'].apply(clean_wl)

    # 必须保留 Clean_WL 作为分组依据
    agg = df_mixed.groupby(['Engine', 'Clean_WL', 'Threads']).agg(
        Lat_mean=('Lat_Avg(us)', 'mean'), IOPS_mean=('IOPS', 'mean'),
        CPU_mean=('AvgCPU(%)', 'mean'), Mem_mean=('PeakMem(MB)', 'mean')
    ).reset_index().fillna(0)
    return agg

# ════════════════════════════════════════════════════════════════
#  Fig 2: Online RW Latency & IOPS (修正版：2x3 Grid)
# ════════════════════════════════════════════════════════════════
def plot_online_rw_lines(df, fig_dir):
    agg = get_mixed_agg_data(df)
    if agg is None: return

    workloads = ['Loop Closure', 'Recent Window', 'Random Range']
    engines_in_data = agg['Engine'].unique()
    engines = sorted(engines_in_data, key=get_engine_idx)
    thread_ticks = sorted(agg['Threads'].unique())

    fig, axes = plt.subplots(2, 3, figsize=(COL_W * 4.5, COL_H * 3.2), sharex=True)
    fig.subplots_adjust(hspace=0.35, wspace=0.45, bottom=0.18)

    for j, wl in enumerate(workloads):
        ax_iops = axes[0, j]
        ax_lat = axes[1, j]
        
        ax_iops.set_title(wl, fontsize=28, fontweight='bold', pad=12)
        
        for eng in engines:
            sub = agg[(agg['Engine'] == eng) & (agg['Clean_WL'] == wl)].sort_values('Threads')
            if sub.empty: continue
                
            color = get_color(eng)
            marker = get_marker(eng)
            label = clean_engine_name(eng)
            x = sub['Threads'].values
            
            y_iops = sub['IOPS_mean'].values
            ax_iops.plot(x, y_iops, color=color, marker=marker, label=label, zorder=4)
            
            y_lat = sub['Lat_mean'].values
            ax_lat.plot(x, y_lat, color=color, marker=marker, label=label, zorder=4)

        ax_lat.set_yscale('log')
        ax_iops.set_xticks(thread_ticks)
        ax_lat.set_xticks(thread_ticks)
        ax_lat.set_xticklabels(thread_ticks, fontweight='bold')
        
        ax_lat.set_xlabel('Read Threads', fontsize=26, fontweight='bold')

        if j == 0:
            ax_iops.set_ylabel('Overall IOPS', fontsize=26, fontweight='bold')
            ax_lat.set_ylabel('Read Latency (μs)', fontsize=26, fontweight='bold')

    handles, labels = axes[0, 0].get_legend_handles_labels()
    handles, labels = handles[::-1], labels[::-1]
    leg = fig.legend(handles, labels, loc='upper center', bbox_to_anchor=(0.5, 1.12), ncol=len(engines), columnspacing=1.0)
    for text in leg.get_texts(): text.set_weight('bold')
    
    _save(fig, fig_dir, 'fig2_micro_online_rw_lines', extra_artists=(leg,))

# ════════════════════════════════════════════════════════════════
#  Fig 3: Online Resources CPU & Mem (修正版：2x3 Grid)
# ════════════════════════════════════════════════════════════════
def plot_online_resources_lines(df, fig_dir):
    agg = get_mixed_agg_data(df)
    if agg is None: return

    workloads = ['Loop Closure', 'Recent Window', 'Random Range']
    engines_in_data = agg['Engine'].unique()
    engines = sorted(engines_in_data, key=get_engine_idx)
    thread_ticks = sorted(agg['Threads'].unique())

    fig, axes = plt.subplots(2, 3, figsize=(COL_W * 4.5, COL_H * 3.2), sharex=True)
    fig.subplots_adjust(hspace=0.35, wspace=0.45, bottom=0.18)

    for j, wl in enumerate(workloads):
        ax_cpu = axes[0, j]
        ax_mem = axes[1, j]
        
        ax_cpu.set_title(wl, fontsize=28, fontweight='bold', pad=12)
        
        for eng in engines:
            sub = agg[(agg['Engine'] == eng) & (agg['Clean_WL'] == wl)].sort_values('Threads')
            if sub.empty: continue
                
            color = get_color(eng)
            marker = get_marker(eng)
            label = clean_engine_name(eng)
            x = sub['Threads'].values
            
            y_cpu = sub['CPU_mean'].values
            ax_cpu.plot(x, y_cpu, color=color, marker=marker, label=label, zorder=4)
            
            y_mem = sub['Mem_mean'].values
            ax_mem.plot(x, y_mem, color=color, marker=marker, label=label, zorder=4)

        ax_mem.set_yscale('log')
        ax_cpu.set_xticks(thread_ticks)
        ax_mem.set_xticks(thread_ticks)
        ax_mem.set_xticklabels(thread_ticks, fontweight='bold')
        
        ax_mem.set_xlabel('Read Threads', fontsize=26, fontweight='bold')

        if j == 0:
            ax_cpu.set_ylabel('CPU Usage(%)', fontsize=26, fontweight='bold')
            ax_mem.set_ylabel('Peak Memory(MB)', fontsize=26, fontweight='bold')

    handles, labels = axes[0, 0].get_legend_handles_labels()
    handles, labels = handles[::-1], labels[::-1]
    leg = fig.legend(handles, labels, loc='upper center', bbox_to_anchor=(0.5, 1.12), ncol=len(engines), columnspacing=1.0)
    for text in leg.get_texts(): text.set_weight('bold')
    
    _save(fig, fig_dir, 'fig3_micro_online_resources_lines', extra_artists=(leg,))

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--csv', default='microbench_results.csv', help='Path to microbench results CSV')
    parser.add_argument('--out_dir', default='figures', help='Output directory for figures')
    args = parser.parse_args()
    os.makedirs(args.out_dir, exist_ok=True)
    
    df = _read_csv(args.csv)
    if df is not None:
        plot_offline_read(df, args.out_dir)
        plot_online_rw_lines(df, args.out_dir)
        plot_online_resources_lines(df, args.out_dir)
    else:
        print(f"Error: Could not read {args.csv}")

if __name__ == '__main__':
    main()