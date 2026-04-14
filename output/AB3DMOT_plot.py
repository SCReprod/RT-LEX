#!/usr/bin/env python3
"""
Publication-quality visualization for AB3DMOT Benchmark results.
Hardcore Broken Axis Version for Line Charts.
Fixes in this version: 
1. Removed 'T' from x-axis ticks.
2. Added (a) and (b) labels to Fig 1.
3. Significantly compressed the vertical height (figsize) of all plots.
"""

import argparse
import os
import numpy as np
import pandas as pd
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import matplotlib.patheffects as pe
import matplotlib.gridspec as gridspec
from matplotlib.ticker import MaxNLocator

# ════════════════════════════════════════════════════════════════
#  Global Style & Strict Sequential Palette
# ════════════════════════════════════════════════════════════════

ENGINE_ORDER = ['rtlex', 'memory', 'rocksdb', 'rosfs', 'sqlite', 'rosbag', 'mcap']
ENGINE_LABELS = ['RT-LEX', 'Memory', 'RocksDB', 'rosfs', 'SQLite', 'rosbag', 'MCAP']

GRADIENT_COLORS = [
    '#92130D', # RT-LEX
    '#BA5944', # Memory
    '#DE7356', # RocksDB
    '#ECA467', # rosfs
    '#EACA8B', # SQLite
    '#8DAF7F', # rosbag
    '#357170'  # MCAP
]

SCALE = 1.0

plt.rcParams.update({
    'font.family':        'serif',
    'font.serif':         ['Times New Roman', 'Times', 'DejaVu Serif'],
    'mathtext.fontset':   'stix',
    'font.weight':        'bold',
    'axes.labelweight':   'bold',
    'axes.titleweight':   'bold',
    'font.size':          24,
    'axes.labelsize':     26,
    'axes.titlesize':     26,
    'xtick.labelsize':    22,
    'ytick.labelsize':    22,
    'legend.fontsize':    22,
    'legend.frameon':     False,
    'axes.linewidth':     2.0,
    'xtick.major.width':  2.0,
    'ytick.major.width':  2.0,
    'xtick.major.size':   8,
    'ytick.major.size':   8,
    'xtick.direction':    'in',
    'ytick.direction':    'in',
    'axes.grid':          True,
    'grid.alpha':         0.4,
    'grid.linestyle':     '--',
    'axes.spines.top':    False,
    'axes.spines.right':  False,
    'lines.linewidth':    4.0,
    'lines.markersize':   14,
})

def get_engine_idx(engine_str):
    eng_lower = str(engine_str).lower()
    for i, eng in enumerate(ENGINE_ORDER):
        if eng in eng_lower: return i
    return len(ENGINE_ORDER)

def get_color(engine):
    idx = get_engine_idx(engine)
    if idx < len(GRADIENT_COLORS): return GRADIENT_COLORS[idx]
    return '#888888'

def get_marker(engine):
    markers = ['*', 'X', 'v', 'D', '^', 's', 'o']
    idx = get_engine_idx(engine)
    if idx < len(markers): return markers[idx]
    return 'o'

def engine_label(eng):
    idx = get_engine_idx(eng)
    if idx < len(ENGINE_LABELS): return ENGINE_LABELS[idx]
    return str(eng)

# ════════════════════════════════════════════════════════════════
#  Robust Broken Axis Helper 
# ════════════════════════════════════════════════════════════════
def plot_broken_axis_helper(fig, gs, df, metric, thread_ticks, engines, title, ylabel, 
                            ylim_bot, ylim_top, xlabel='Read Threads', yticks_bot=None, yticks_top=None):
    inner_gs = gridspec.GridSpecFromSubplotSpec(2, 1, subplot_spec=gs, height_ratios=[1, 3], hspace=0.08)
    
    ax_top = fig.add_subplot(inner_gs[0])
    ax_bot = fig.add_subplot(inner_gs[1], sharex=ax_top)

    for eng in engines:
        sub = df[df['Engine'] == eng].sort_values('Threads')
        if sub.empty: continue
        x = sub['Threads'].values
        y = sub[metric].values
        c = get_color(eng)
        m = get_marker(eng)
        lbl = engine_label(eng)
        
        ax_top.plot(x, y, color=c, marker=m, label=lbl, zorder=4)
        ax_bot.plot(x, y, color=c, marker=m, label=lbl, zorder=4)

    ax_top.set_ylim(ylim_top[0], ylim_top[1])
    ax_bot.set_ylim(ylim_bot[0], ylim_bot[1])

    ax_top.spines['bottom'].set_visible(False)
    ax_bot.spines['top'].set_visible(False)
    
    ax_top.tick_params(labeltop=False, bottom=False, labelbottom=False)
    ax_bot.xaxis.tick_bottom()

    if yticks_top is not None:
        ax_top.set_yticks(yticks_top)
    else:
        ax_top.yaxis.set_major_locator(MaxNLocator(4, prune='lower'))
        
    if yticks_bot is not None:
        ax_bot.set_yticks(yticks_bot)
    else:
        ax_bot.yaxis.set_major_locator(MaxNLocator(prune='upper'))

    dx = 0.015
    dy_bot = 0.015
    dy_top = dy_bot * 3  

    kwargs = dict(color='k', clip_on=False, linewidth=2.0)
    
    kwargs.update(transform=ax_top.transAxes)
    ax_top.plot((-dx, +dx), (-dy_top, +dy_top), **kwargs)        

    kwargs.update(transform=ax_bot.transAxes)
    ax_bot.plot((-dx, +dx), (1 - dy_bot, 1 + dy_bot), **kwargs)  

    # 【修改】：去掉 'T'，只留数字
    ax_bot.set_xticks(thread_ticks)
    ax_bot.set_xticklabels([f'{int(t)}' for t in thread_ticks], fontweight='bold')
    
    # 动态应用传入的 xlabel（包含 (a) 或 (b) 等）
    ax_bot.set_xlabel(xlabel, fontsize=26, fontweight='bold')
    
    if title:
        ax_top.set_title(title, fontsize=28, fontweight='bold', pad=15)
        
    fig.text(0.04, 0.5, ylabel, va='center', rotation='vertical', fontsize=26, fontweight='bold')
    
    return ax_top, ax_bot

# ════════════════════════════════════════════════════════════════
#  Fig 1: I/O Latency
# ════════════════════════════════════════════════════════════════
def plot_io_latency(df, fig_dir):
    df_valid = df[df['Status'].str.contains('Success', case=False)].copy()
    if df_valid.empty: return

    thread_ticks = sorted(df_valid['Threads'].unique())
    engines = sorted(df_valid['Engine'].unique(), key=get_engine_idx)

    # 【修改】：高度从 6.0 压扁到 4.2
    fig = plt.figure(figsize=(15.5, 4.2))
    gs = gridspec.GridSpec(1, 2, figure=fig, wspace=0.3)

    # --- 左侧：Read Latency ---
    # Data clusters: rtlex/rocksdb/rosfs/memory ~2-193, sqlite ~16-3972
    # Use broken axis: bot for low-latency engines, top for sqlite's high values
    inner_gs_read = gridspec.GridSpecFromSubplotSpec(2, 1, subplot_spec=gs[0], height_ratios=[1, 3], hspace=0.08)
    ax_read_top = fig.add_subplot(inner_gs_read[0])
    ax_read = fig.add_subplot(inner_gs_read[1], sharex=ax_read_top)

    ax_read_top.set_title('Avg Read Latency', fontsize=28, fontweight='bold', pad=15)
    for eng in engines:
        sub = df_valid[df_valid['Engine'] == eng].sort_values('Threads')
        if sub.empty: continue
        ax_read_top.plot(sub['Threads'].values, sub['Avg_Read_Lat_us'].values, 
                     color=get_color(eng), marker=get_marker(eng), label=engine_label(eng), zorder=4)
        ax_read.plot(sub['Threads'].values, sub['Avg_Read_Lat_us'].values, 
                     color=get_color(eng), marker=get_marker(eng), label=engine_label(eng), zorder=4)
    
    ax_read_top.set_ylim(3000, 4200)
    ax_read_top.set_yticks([3200, 3600, 4000])
    ax_read.set_ylim(-10, 250)
    ax_read.set_yticks([0, 50, 100, 150, 200])

    ax_read_top.spines['bottom'].set_visible(False)
    ax_read.spines['top'].set_visible(False)
    ax_read_top.tick_params(labeltop=False, bottom=False, labelbottom=False)
    ax_read.xaxis.tick_bottom()

    # Diagonal break marks
    dx = 0.015; dy_bot = 0.015; dy_top = dy_bot * 3
    kwargs = dict(color='k', clip_on=False, linewidth=2.0)
    kwargs.update(transform=ax_read_top.transAxes)
    ax_read_top.plot((-dx, +dx), (-dy_top, +dy_top), **kwargs)
    kwargs.update(transform=ax_read.transAxes)
    ax_read.plot((-dx, +dx), (1 - dy_bot, 1 + dy_bot), **kwargs)

    ax_read.set_xticks(thread_ticks)
    
    # 【修改】：去掉 'T'
    ax_read.set_xticklabels([f'{int(t)}' for t in thread_ticks], fontweight='bold')
    
    # 【修改】：打上 (a) 标签
    ax_read.set_xlabel('(a) Read Threads', fontsize=26, fontweight='bold')
    ax_read.set_ylabel('Latency (μs)', fontsize=26, fontweight='bold')

    # --- 右侧：Write Latency ---
    ylim_bot = (-30, 500)
    yticks_bot = [0, 100, 200, 300, 400]  
    
    ylim_top = (1600, 2300) 
    yticks_top = [1700, 1900, 2100]  
    
    plot_broken_axis_helper(
        fig, gs[1], df_valid, metric='P99_Write_Lat_us', 
        thread_ticks=thread_ticks, engines=engines,
        title='P99 Write Latency', ylabel='', 
        ylim_bot=ylim_bot, ylim_top=ylim_top,
        xlabel='(b) Read Threads', # 【修改】：打上 (b) 标签
        yticks_bot=yticks_bot, yticks_top=yticks_top
    )

    handles, labels = ax_read.get_legend_handles_labels()
    handles, labels = handles[::-1], labels[::-1]
    # 图例位置微调以适应压扁的图表
    leg = fig.legend(handles, labels, loc='upper center', bbox_to_anchor=(0.5, 1.25), ncol=len(engines), columnspacing=1.0)
    for text in leg.get_texts(): text.set_weight('bold')
    
    fig.savefig(os.path.join(fig_dir, 'fig1_AB3DMOT_Latency.pdf'), bbox_extra_artists=(leg,), bbox_inches='tight')
    fig.savefig(os.path.join(fig_dir, 'fig1_AB3DMOT_Latency.png'), bbox_extra_artists=(leg,), bbox_inches='tight', dpi=200)
    plt.close(fig)
    print(f'  saved fig1_AB3DMOT_Latency.pdf/.png')

# ════════════════════════════════════════════════════════════════
#  Fig 2: Pipeline Throughput (Merged into a single graph)
# ════════════════════════════════════════════════════════════════
def plot_throughput(df, fig_dir):
    df_valid = df[df['Status'].str.contains('Success', case=False)].copy()
    if df_valid.empty: return

    thread_ticks = sorted(df_valid['Threads'].unique())
    engines = sorted(df_valid['Engine'].unique(), key=get_engine_idx)

    # 【修改】：高度从 6.0 压扁到 4.2
    fig, ax = plt.subplots(1, 1, figsize=(8.6, 4.2))
    fig.subplots_adjust(bottom=0.20, top=0.85)

    ax.set_title('Pipeline Throughput', fontsize=28, fontweight='bold', pad=15)
    
    for eng in engines:
        sub = df_valid[df_valid['Engine'] == eng].sort_values('Threads')
        if sub.empty: continue
        ax.plot(sub['Threads'].values, sub['Reads_per_sec'].values, 
                color=get_color(eng), marker=get_marker(eng), label=engine_label(eng), zorder=4)

    ax.set_yscale('linear')
    ax.set_ylim(bottom=-3000) 
    ax.set_xticks(thread_ticks)
    # 【修改】：去掉 'T'
    ax.set_xticklabels([f'{int(t)}' for t in thread_ticks], fontweight='bold')
    ax.set_xlabel('Read Threads', fontsize=26, fontweight='bold')
    ax.set_ylabel('Operations / sec', fontsize=26, fontweight='bold')

    handles, labels = ax.get_legend_handles_labels()
    handles, labels = handles[::-1], labels[::-1]
    leg = fig.legend(handles, labels, loc='upper center', bbox_to_anchor=(0.5, 1.25), ncol=min(4, len(engines)), columnspacing=1.0)
    for text in leg.get_texts(): text.set_weight('bold')
    
    fig.savefig(os.path.join(fig_dir, 'fig2_AB3DMOT_Throughput.pdf'), bbox_extra_artists=(leg,), bbox_inches='tight')
    fig.savefig(os.path.join(fig_dir, 'fig2_AB3DMOT_Throughput.png'), bbox_extra_artists=(leg,), bbox_inches='tight', dpi=200)
    plt.close(fig)
    print(f'  saved fig2_AB3DMOT_Throughput.pdf/.png')

# ════════════════════════════════════════════════════════════════
#  Fig 3: End-to-End Time
# ════════════════════════════════════════════════════════════════
def plot_e2e_time(df, fig_dir):
    df_valid = df[df['Status'].str.contains('Success', case=False)].copy()
    if df_valid.empty: return

    thread_ticks = sorted(df_valid['Threads'].unique())
    engines = sorted(df_valid['Engine'].unique(), key=get_engine_idx)

    # Three data clusters: rtlex/rosfs/memory ~5-15, rocksdb ~110, sqlite ~400
    # Use log scale to show all clusters clearly
    fig, ax = plt.subplots(1, 1, figsize=(8.6, 4.2))
    fig.subplots_adjust(bottom=0.20, top=0.85)

    for eng in engines:
        sub = df_valid[df_valid['Engine'] == eng].sort_values('Threads')
        if sub.empty: continue
        ax.plot(sub['Threads'].values, sub['End2End_Time_s'].values,
                color=get_color(eng), marker=get_marker(eng), label=engine_label(eng), zorder=4)

    ax.set_yscale('log')
    ax.set_yticks([1, 5, 10, 50, 100, 500])
    ax.set_yticklabels(['1', '5', '10', '50', '100', '500'])
    ax.set_ylim(2, 600)
    ax.set_xticks(thread_ticks)
    ax.set_xticklabels([f'{int(t)}' for t in thread_ticks], fontweight='bold')
    ax.set_xlabel('Read Threads', fontsize=26, fontweight='bold')
    ax.set_ylabel('Time (s)', fontsize=26, fontweight='bold')

    handles, labels = ax.get_legend_handles_labels()
    handles, labels = handles[::-1], labels[::-1]
    leg = fig.legend(handles, labels, loc='upper center', bbox_to_anchor=(0.5, 1.25), ncol=min(4, len(engines)), columnspacing=1.0)
    for text in leg.get_texts(): text.set_weight('bold')

    fig.savefig(os.path.join(fig_dir, 'fig3_AB3DMOT_E2E_Time.pdf'), bbox_extra_artists=(leg,), bbox_inches='tight')
    fig.savefig(os.path.join(fig_dir, 'fig3_AB3DMOT_E2E_Time.png'), bbox_extra_artists=(leg,), bbox_inches='tight', dpi=200)
    plt.close(fig)
    print(f'  saved fig3_AB3DMOT_E2E_Time.pdf/.png')

# ════════════════════════════════════════════════════════════════
#  Main Execution
# ════════════════════════════════════════════════════════════════
def main():
    parser = argparse.ArgumentParser(description='AB3DMOT Line Chart Plotter')
    parser.add_argument('--csv', required=True, help='Path to ab3dmot_stress_results.csv')
    parser.add_argument('--out_dir', required=True, help='Directory to save figures')
    args = parser.parse_args()

    os.makedirs(args.out_dir, exist_ok=True)

    df = pd.read_csv(args.csv)
    df.columns = df.columns.str.strip()
    
    df['Engine'] = df['Engine'].astype(str).str.strip().str.lower()
    for col in ['Threads', 'End2End_Time_s', 'Writes_per_sec', 'Reads_per_sec', 'Avg_Read_Lat_us', 'P99_Write_Lat_us']:
        if col in df.columns:
            df[col] = pd.to_numeric(df[col], errors='coerce').fillna(0)

    plot_io_latency(df, args.out_dir)
    plot_throughput(df, args.out_dir)
    plot_e2e_time(df, args.out_dir)

    print('[AB3DMOT_plot] Flattened dimensions applied successfully.')

if __name__ == '__main__':
    main()