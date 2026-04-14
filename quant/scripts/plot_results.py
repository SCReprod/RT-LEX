#!/usr/bin/env python3
"""
Publication-quality visualization for RT-LEX motivation experiments.
Style: Top-tier systems venue (VLDB / SIGMOD / OSDI / SOSP / FAST).
Features: BOLD and ENLARGED fonts everywhere for maximum visual impact.
- Exp 1: Added 1.5px black edgecolors to bars.
- Exp 3: Added 1.5px black edgecolors, narrowed bars, and reduced gaps.
- Exp 4: Scaled down proportionally (figsize, fonts, linewidths, markers).
"""

import argparse
import csv
import os
import sys
import numpy as np
import pandas as pd
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import matplotlib.ticker as mticker
import matplotlib.lines as mlines
import matplotlib.patheffects as pe

# ════════════════════════════════════════════════════════════════
#  Global Style & New Color Palette
# ════════════════════════════════════════════════════════════════

USER_PALETTE = ['#2B4552', '#357170', '#409C8C', '#8DAF7F', '#DBE9B9', '#FCECBA', '#EACA8B', '#ECA467', '#DE7356', '#BA5944', '#92130D']
COLORS = ['#357170', '#409C8C', '#8DAF7F', '#EACA8B', '#ECA467', '#DE7356', '#BA5944']
CRASH_COLOR = '#92130D'
HATCHES = ['///', '\\\\\\', '|||', '---', 'xxx', '...', '+++', 'ooo']

COL_W = 3.45
COL_H = 2.20

plt.rcParams.update({
    'font.family':        'serif',
    'font.serif':         ['Times New Roman', 'Times', 'DejaVu Serif'],
    'mathtext.fontset':   'stix',
    'font.weight':        'bold',       # 全局加粗
    'axes.labelweight':   'bold',       # 轴标签加粗
    'axes.titleweight':   'bold',       # 标题加粗
    'font.size':          24,           # 放大基础字号
    'axes.labelsize':     26,           # 放大轴标签
    'axes.titlesize':     26,           # 放大标题
    'xtick.labelsize':    22,           # 放大刻度
    'ytick.labelsize':    22,           # 放大刻度
    'legend.fontsize':    22,           # 放大图例
    'legend.frameon':     False,
    'axes.linewidth':     1.5,          # 加粗轴线
    'xtick.major.width':  1.5,          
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
    'lines.linewidth':    4.0,          # 加粗折线
    'lines.markersize':   14,           # 放大标记点
    'savefig.dpi':        300,
    'savefig.bbox':       'tight',
    'savefig.pad_inches': 0.1, 
})

TEXT_PE = [pe.withStroke(linewidth=5, foreground="white")] # 加粗描边

def _save(fig, fig_dir, name, extra_artists=None):
    bbox_extra = extra_artists if extra_artists else []
    fig.savefig(os.path.join(fig_dir, f'{name}.pdf'), bbox_extra_artists=bbox_extra, bbox_inches='tight')
    plt.close(fig)
    print(f'  saved {name}.pdf')

def _read_csv(path):
    if not os.path.exists(path):
        return None
    try:
        return pd.read_csv(path)
    except pd.errors.ParserError:
        # Some result files contain extra trailing empty fields on a subset of rows.
        # Normalize them to the header width instead of failing the entire plot pass.
        with open(path, newline='') as f:
            rows = list(csv.reader(f))
        if not rows:
            return None
        header = rows[0]
        width = len(header)
        normalized = [header]
        for row in rows[1:]:
            if len(row) > width:
                row = row[:width]
            elif len(row) < width:
                row = row + [''] * (width - len(row))
            normalized.append(row)
        df = pd.DataFrame(normalized[1:], columns=normalized[0])
        for col in df.columns:
            try:
                df[col] = pd.to_numeric(df[col])
            except (ValueError, TypeError):
                pass
        return df

# ════════════════════════════════════════════════════════════════
#  Exp 1: B+ Tree Space
# ════════════════════════════════════════════════════════════════
def plot_exp1(results_dir, fig_dir):
    df = _read_csv(os.path.join(results_dir, 'exp1_btree_fragmentation.csv'))
    if df is None: return

    sys_order = ['sqlite_rosbag', 'berkeleydb', 'lmdb', 'wiredtiger']
    sys_label = {'sqlite_rosbag': 'SQLite', 'berkeleydb': 'BerkeleyDB', 'lmdb': 'LMDB', 'wiredtiger': 'WiredTiger'}
    present = [s for s in sys_order if s in df['system'].unique()]

    agg = df.groupby(['system', 'payload_size']).agg(space_amp=('space_amplification', 'mean')).reset_index()
    psizes = sorted(agg['payload_size'].unique())
    n_sys, n_ps = len(present), len(psizes)
    bar_w, x = 0.85 / n_sys, np.arange(n_ps)

    # 适度拓宽画布适应大字体
    fig, ax = plt.subplots(figsize=(COL_W * 2.8, COL_H * 1.5))
    fig.subplots_adjust(bottom=0.20)

    all_vals = []
    for i, sys_name in enumerate(present):
        sub = agg[agg['system'] == sys_name]
        vals = [float(sub[sub['payload_size'] == p]['space_amp'].values[0]) if p in sub['payload_size'].values else 0 for p in psizes]
        all_vals.extend(vals)
        # 加入 edgecolor='#333333' 和 linewidth=2 的黑色边框
        bars = ax.bar(x + (i - (n_sys - 1) / 2) * bar_w, vals, bar_w * 0.88, color=COLORS[i], hatch=HATCHES[i], edgecolor='#333333', linewidth=2, label=sys_label.get(sys_name, sys_name), zorder=3)
        for b, v in zip(bars, vals):
            if v > 0:
                ax.text(b.get_x() + b.get_width() / 2, v + 0.1, f'{v:.1f}', ha='center', va='bottom', fontsize=20, color='#333', fontweight='bold', path_effects=TEXT_PE, zorder=6)

    ax.set_ylim(0, max(all_vals) * 1.35 if all_vals else 4.5)
    
    ax.axhline(y=1.0, color=COLORS[-1], linestyle='--', linewidth=4.0, alpha=0.9, zorder=5)
    ax.text(x[-1] - 0.4, 0.8, 'Optimal', ha='center', va='top', fontsize=24, color=COLORS[-1], fontweight='bold', path_effects=TEXT_PE, zorder=6)
    
    ax.set_xticks(x)
    ax.set_xticklabels([f'{p} B' for p in psizes], fontweight='bold')
    ax.set_xlabel('Payload Size', fontweight='bold')
    ax.set_ylabel('Space Amplification (x)', fontweight='bold')
    
    leg = ax.legend(loc='lower center', bbox_to_anchor=(0.5, 0.8), ncol=2, columnspacing=1.5)
    for text in leg.get_texts(): text.set_weight('bold')
    _save(fig, fig_dir, 'exp1_btree_space', extra_artists=(leg,))

# ════════════════════════════════════════════════════════════════
#  Exp 2: MemTable Tradeoff
# ════════════════════════════════════════════════════════════════
def plot_exp2(results_dir, fig_dir):
    df = _read_csv(os.path.join(results_dir, 'exp2_lsm_memtable.csv'))
    if df is None: return
    df = df.sort_values('write_buffer_size_mb').copy()
        
    fig, (ax_mem, ax_lat) = plt.subplots(1, 2, figsize=(COL_W * 4.2, COL_H * 2.1))
    fig.subplots_adjust(bottom=0.25, wspace=0.35)

    labels = [f"{int(r)}MB" for r in df['write_buffer_size_mb']]
    x = np.arange(len(labels))

    # Panel (a)
    mem_overhead = (df['delta_rss_bytes'].values / (1024**2)).tolist()
    ax_mem.plot(x, mem_overhead, marker='s', color=COLORS[1], linewidth=4.0, markersize=14, zorder=4, markeredgecolor='white')
    for i, v in enumerate(mem_overhead):
        ax_mem.annotate(f'{v:.0f}', xy=(x[i], v), xytext=(0, 10), textcoords="offset points", ha='center', va='bottom', fontsize=22, fontweight='bold', path_effects=TEXT_PE)

    ax_mem.set_xticks(x)
    ax_mem.set_xticklabels(labels, rotation=35, ha='right', fontweight='bold')
    ax_mem.set_ylabel('Peak Memory (MB)', fontweight='bold')
    ax_mem.set_xlabel('(a)', labelpad=10, fontweight='bold')
    ax_mem.set_ylim(0, max(mem_overhead) * 1.4)

    # Panel (b)
    w_max = df['max_latency_us'].values / 1000.0
    r_p99 = df['read_p99_us'].values / 1000.0
    
    ax_lat.plot(x, w_max, marker='^', color=COLORS[-2], linewidth=4.0, markersize=14, label='Write Max', zorder=4, markeredgecolor='white')
    ax_lat.plot(x, r_p99, marker='D', color=COLORS[0], linewidth=4.0, markersize=14, label='Read P99', zorder=5, markeredgecolor='white')

    for i in range(len(x)):
        ax_lat.annotate(f'{w_max[i]:.1f}', xy=(x[i], w_max[i]), xytext=(10, 5), textcoords="offset points", ha='center', va='bottom', fontsize=20, color=COLORS[-2], fontweight='bold', path_effects=TEXT_PE, zorder=6)
        ax_lat.annotate(f'{r_p99[i]:.2f}', xy=(x[i], r_p99[i]), xytext=(5, 10), textcoords="offset points", ha='center', va='bottom', fontsize=20, color=COLORS[0], fontweight='bold', path_effects=TEXT_PE, zorder=6)

    ax_lat.set_xticks(x)
    ax_lat.set_xticklabels(labels, rotation=35, ha='right', fontweight='bold')
    ax_lat.set_ylabel('Latency (ms)', fontweight='bold')
    ax_lat.set_xlabel('(b)', labelpad=10, fontweight='bold')
    ax_lat.set_yscale('log')
    ax_lat.set_ylim(bottom=min(r_p99)*0.2, top=max(max(w_max), max(r_p99)) * 50) 
    
    leg = ax_lat.legend(loc='upper right', ncol=1)
    for text in leg.get_texts(): text.set_weight('bold')

    _save(fig, fig_dir, 'exp2_lsm_memtable_tradeoff')

# ════════════════════════════════════════════════════════════════
#  Exp 3: TSDB Resource
# ════════════════════════════════════════════════════════════════
def plot_exp3(results_dir, fig_dir):
    df = _read_csv(os.path.join(results_dir, 'exp3_tsdb_resource.csv'))
    if df is None: return
    if 'peak_rss_mb' not in df.columns: df['peak_rss_mb'] = df['peak_rss_bytes'].astype(float) / (1024**2)

    def get_order(sys_name):
        sys_lower = str(sys_name).lower()
        if 'raw' in sys_lower or 'pwrite' in sys_lower: return 0, 'Raw File'
        if 'tdengine' in sys_lower: return 1, 'TDengine'
        if 'iotdb' in sys_lower: return 2, 'Apache IoTDB'
        if 'vm' in sys_lower or 'victoria' in sys_lower: return 3, 'Victoria\nMetrics'
        if 'influx' in sys_lower: return 4, 'InfluxDB'
        return 5, sys_name

    df['order_idx'], df['clean_sys'] = zip(*df['system'].apply(get_order))
    df_plot = df.sort_values('order_idx').copy()

    systems, rss, cpu = df_plot['clean_sys'].values, df_plot['peak_rss_mb'].values, df_plot['peak_cpu_pct'].values
    crashed = np.array([('Victoria\nMetrics' in s or 'InfluxDB' in s) for s in systems])
    x = np.arange(len(systems))

    fig, ax1 = plt.subplots(figsize=(COL_W * 2.8, COL_H * 2.5))
    fig.subplots_adjust(top=0.85, bottom=0.20) 
    ax2 = ax1.twinx()

    WARM_CPU = '#ECA467'
    WARM_MEM = '#BA5944'

    ax1.bar(x, cpu, 0.3, color=WARM_CPU, edgecolor='#333333', linewidth=2, hatch=HATCHES[0], label='Peak CPU (Left)', zorder=3)
    ax2.plot(x, rss, color=WARM_MEM, linewidth=5.0, zorder=3, label='Peak Memory (Right)')
    
    for i in range(len(x)):
        if crashed[i]:
            ax2.plot(x[i], rss[i], marker='X', color=CRASH_COLOR, markersize=22, markeredgecolor='white', markeredgewidth=2.0, zorder=5)
        else:
            ax2.plot(x[i], rss[i], marker='D', color=WARM_MEM, markersize=18, markeredgecolor='white', markeredgewidth=2.0, zorder=4)

    ax1.set_xticks(x)
    ax1.set_xticklabels([s.replace(' ', '\n') for s in systems], fontweight='bold')
    for tick, is_c in zip(ax1.get_xticklabels(), crashed):
        if is_c: 
            tick.set_color(CRASH_COLOR)
            tick.set_fontweight('bold')

    ax1.set_ylabel('Cumulative CPU Usage (%)', fontweight='bold')
    ax1.set_ylim(0, max(cpu) * 1.5) 
    
    ax2.set_ylabel('Peak RSS Memory (MB)', fontweight='bold')
    ax2.set_yscale('log')
    ax2.set_ylim(0.01, max(rss) * 100)

    lines1, labels1 = ax1.get_legend_handles_labels()
    lines2, labels2 = ax2.get_legend_handles_labels()
    crash_legend = mlines.Line2D([], [], color='none', marker='X', markeredgecolor='white', markerfacecolor=CRASH_COLOR, markersize=18, label='Peak Memory Before Crash')
    
    leg = ax1.legend(lines1 + lines2 + [crash_legend], labels1 + labels2 + ['Peak Memory Before Crash'], loc='upper center', bbox_to_anchor=(0.5, 1.25), ncol=2, columnspacing=1.5)
    for text in leg.get_texts(): text.set_weight('bold')
    
    _save(fig, fig_dir, 'exp3_tsdb_resource', extra_artists=(leg,))
    
# ════════════════════════════════════════════════════════════════
#  Exp 4: Learned Index (SCALED DOWN)
# ════════════════════════════════════════════════════════════════
def plot_exp4(results_dir, fig_dir):
    df = _read_csv(os.path.join(results_dir, 'exp4_learned_index_memory.csv'))
    if df is None: return

    # --- 等比例缩放因子 ---
    SCALE = 0.5 
    
    scaled_rc = {
        'font.size': 24 * SCALE,
        'axes.labelsize': 26 * SCALE,
        'xtick.labelsize': 22 * SCALE,
        'ytick.labelsize': 22 * SCALE,
        'legend.fontsize': 22 * SCALE,
        'axes.linewidth': 1.5 * SCALE,
        'xtick.major.width': 1.5 * SCALE,
        'ytick.major.width': 1.5 * SCALE,
        'xtick.major.size': 6 * SCALE,
        'ytick.major.size': 6 * SCALE,
    }

    with plt.rc_context(scaled_rc):
        fig, ax = plt.subplots(figsize=(COL_W * 2.3 * SCALE, COL_H * 2.2 * SCALE))
        fig.subplots_adjust(bottom=0.25)
        markers = {'PGM-Index': 's', 'ALEX': 'o', 'LIPP': '^'}
        WARM_PALETTE = ['#EACA8B', '#ECA467', '#BA5944']

        for i, name in enumerate(df['index_name'].unique()):
            sub = df[df['index_name'] == name].sort_values('num_keys')
            # 缩放线宽和标记点大小
            ax.plot(sub['num_keys'].values / 1e6, sub['total_memory_bytes'].values / (1024**2), marker=markers.get(name, 'D'), color=WARM_PALETTE[i % len(WARM_PALETTE)], label=name, markersize=14 * SCALE, linewidth=4.0 * SCALE)

        ax.set_xscale('log')
        ax.set_yscale('log')
        ax.set_xlabel('Number of Keys (Millions)', fontweight='bold')
        ax.set_ylabel('Total Memory (MB)', fontweight='bold')
        
        leg = ax.legend(loc='upper left')
        for text in leg.get_texts(): text.set_weight('bold')
        
        ax.xaxis.set_major_formatter(mticker.FuncFormatter(lambda x, _: f'{int(x)}M' if x >= 1 else f'{x:.1f}M'))
        ax.yaxis.set_major_formatter(mticker.FuncFormatter(lambda y, _: f'{int(y)}' if y >= 1 else f'{y:.1f}'))

        _save(fig, fig_dir, 'exp4_learned_index_memory')

# ════════════════════════════════════════════════════════════════
#  Exp 5: Segment Count Analysis
# ════════════════════════════════════════════════════════════════
def plot_exp5_segments(results_dir, fig_dir):
    df = _read_csv(os.path.join(results_dir, 'exp5_segment_count.csv'))
    if df is None: return

    def fix_sensor_type(t):
        t = str(t).lower()
        if 'camera' in t or 'image' in t or 'dvs' in t: return 'Camera/DVS'
        if 'imu' in t or 'mag' in t: return 'IMU/Mag'
        if 'lidar' in t or 'velodyne' in t or 'points' in t: return 'LiDAR'
        if 'gnss' in t or 'ublox' in t or 'fix' in t or 'nav' in t: return 'GNSS'
        return 'Other'

    df['sensor_type'] = df['topic'].apply(fix_sensor_type)
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(COL_W * 4.6, COL_H * 2.2))
    fig.subplots_adjust(left=0.1, top=0.85, bottom=0.25, wspace=0.30)

    PURE_TEAL_PALETTE = ['#2B4552', '#357170', '#409C8C', '#8DAF7F', '#DBE9B9']
    stype_colors = {'IMU/Mag': PURE_TEAL_PALETTE[0], 'Camera/DVS': PURE_TEAL_PALETTE[1], 'LiDAR': PURE_TEAL_PALETTE[2], 'GNSS': PURE_TEAL_PALETTE[3], 'Other': PURE_TEAL_PALETTE[4]}
    stype_markers = {'IMU/Mag': 'o', 'Camera/DVS': 's', 'LiDAR': '^', 'GNSS': 'D', 'Other': 'X'}

    # Panel (a)
    df_e16 = df[df['epsilon'] == 16.0].copy()
    for stype in sorted(df_e16['sensor_type'].unique()):
        sub = df_e16[df_e16['sensor_type'] == stype]
        ax1.scatter(sub['num_messages'], sub['num_segments'], c=stype_colors.get(stype, PURE_TEAL_PALETTE[4]), marker=stype_markers.get(stype, 'o'), s=180, alpha=0.9, edgecolors='white', linewidths=1.5, zorder=4)

    max_msg = df_e16['num_messages'].max() * 1.5 if not df_e16.empty else 100000
    line_worst, = ax1.plot([10, max_msg], [5, max_msg / 2], '--', color=CRASH_COLOR, linewidth=4.0, alpha=0.8, zorder=2)

    ax1.set_xscale('log')
    ax1.set_yscale('log')
    ax1.set_xlim(100, max_msg)
    ax1.set_ylim(bottom=0.5, top=max_msg)
    ax1.set_xlabel('Total Messages in Topic\n(a)', labelpad=10, fontweight='bold', fontsize=30)
    ax1.set_ylabel('Number of Segments', fontweight='bold', fontsize=30)
    ax1.tick_params(axis='both', labelsize=26)
    leg1 = ax1.legend([line_worst], ['Worst: 2 msgs/seg'], loc='upper left', fontsize=24)
    for text in leg1.get_texts(): text.set_weight('bold')

    # Panel (b)
    epsilons = sorted(df['epsilon'].unique())
    for stype in sorted(df['sensor_type'].unique()):
        sub = df[df['sensor_type'] == stype]
        if sub.empty: continue
        y_vals = [(sub[sub['epsilon'] == eps]['num_messages'].sum() / sub[sub['epsilon'] == eps]['num_segments'].sum()) if not sub[sub['epsilon'] == eps].empty and sub[sub['epsilon'] == eps]['num_segments'].sum() > 0 else np.nan for eps in epsilons]
        ax2.plot(epsilons, y_vals, marker=stype_markers.get(stype, 'o'), color=stype_colors.get(stype, PURE_TEAL_PALETTE[4]), linewidth=4.0, markersize=14, markeredgecolor='white', zorder=4)

    ax2.set_yscale('log')
    ax2.set_xticks(epsilons)
    ax2.set_xticklabels([str(int(e)) for e in epsilons], fontweight='bold', fontsize=26)
    ax2.set_xlabel(r'Error Bound $\epsilon$ (nanoseconds)' + '\n(b)', labelpad=10, fontweight='bold', fontsize=30)
    ax2.set_ylabel('Msgs / Seg', fontweight='bold', fontsize=30)
    ax2.tick_params(axis='y', labelsize=26)

    present_stypes = sorted(df['sensor_type'].unique())
    legend_handles = [mlines.Line2D([], [], color=stype_colors.get(s, PURE_TEAL_PALETTE[4]), marker=stype_markers.get(s, 'o'), linestyle='-', linewidth=4.0, markersize=14, markeredgecolor='white', label=s) for s in present_stypes]
    
    leg2 = fig.legend(handles=legend_handles, loc='upper center', bbox_to_anchor=(0.5, 1.08), ncol=len(present_stypes), columnspacing=1.0, fontsize=26)
    for text in leg2.get_texts(): text.set_weight('bold')
    
    _save(fig, fig_dir, 'exp5_learned_segment_count', extra_artists=(leg2,))

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--results_dir', default='results')
    parser.add_argument('--figures_dir', default='results/figures')
    args = parser.parse_args()
    os.makedirs(args.figures_dir, exist_ok=True)
    
    plot_exp1(args.results_dir, args.figures_dir)
    plot_exp2(args.results_dir, args.figures_dir)
    plot_exp3(args.results_dir, args.figures_dir)
    plot_exp4(args.results_dir, args.figures_dir)
    plot_exp5_segments(args.results_dir, args.figures_dir)

if __name__ == '__main__':
    main()