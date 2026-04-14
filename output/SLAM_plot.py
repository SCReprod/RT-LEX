#!/usr/bin/env python3
"""
Publication-quality visualization for Multi-SLAM Benchmarks.
Features: 
- FIX OVERLAP: Text annotations mapped to top twinx layer to prevent line overlap.
- NARROW BARS & SMALL GAPS: Achieved by compressing the physical `figsize` width.
- SHORTER FIGURE 2: Reduced figsize height and tighter Y-axis limits.
- FIXED LEGEND: Properly saved extra bounding box for the external legend in Fig 2.
- STRICT sequential gradient colors from left (RT-LEX) to right.
- Dark edgecolors (#333333) for bars and hatches to ensure high contrast.
- RT-LEX far left in all charts and legends.
- FIG 2 SCALED DOWN: Memory figure is proportionally scaled down.
"""

import argparse
import os
import numpy as np
import pandas as pd
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import matplotlib.ticker as mticker
import matplotlib.patheffects as pe
from matplotlib.patches import Patch
import matplotlib.lines as mlines

# ════════════════════════════════════════════════════════════════
#  Global Style & Strict Sequential Gradient
# ════════════════════════════════════════════════════════════════

STATIC_COLORS = {
    'rtlex':    '#92130D',  # 深红
    'memory':   '#BA5944',  # 砖红
    'rocksdb':  '#DE7356',  # 橙红
    'sqlite':   '#ECA467',  # 浅橙
    'rosfs':    '#EACA8B',  # 暖黄
    'mcap':     '#8DAF7F',  # 浅绿
    'rosbag':   '#357170'   # 深青
}

# 全局样式配置
plt.rcParams.update({
    'font.family':        'serif',
    'font.serif':         ['Times New Roman', 'Times', 'DejaVu Serif'],
    'mathtext.fontset':   'stix',
    'font.weight':        'bold',       
    'axes.labelweight':   'bold',       
    'axes.titleweight':   'bold',       
    'font.size':          16,           
    'axes.labelsize':     18,           
    'axes.titlesize':     18,           
    'xtick.labelsize':    15,           
    'ytick.labelsize':    15,           
    'legend.fontsize':    14,           
    'legend.frameon':     False,
    'axes.linewidth':     1.5,          
    'xtick.major.width':  1.5,          
    'ytick.major.width':  1.5,
    'xtick.major.size':   5,
    'ytick.major.size':   5,
    'xtick.direction':    'in',
    'ytick.direction':    'in',
    'axes.grid':          True,
    'grid.alpha':         0.3,
    'grid.linestyle':     '--',
    'axes.spines.top':    False,
    'axes.spines.right':  False,
    'savefig.dpi':        300,
    'savefig.bbox':       'tight',
    'savefig.pad_inches': 0.1, 
})

TEXT_PE = [pe.withStroke(linewidth=3, foreground="white")]
ERR_KWARGS = dict(ecolor='#222222', elinewidth=1.5, capsize=4, capthick=1.5, zorder=6)
BAR_EDGE = '#333333'  

COMPACT_BAR_W = 0.6 

def _save(fig, fig_dir, name, extra_artists=None):
    fig.tight_layout()
    bbox_extra = extra_artists if extra_artists else []
    fig.savefig(os.path.join(fig_dir, f'{name}.pdf'), bbox_extra_artists=bbox_extra, bbox_inches='tight')
    plt.close(fig)
    print(f'  saved {name}.pdf')

def get_color(engine):
    eng_lower = str(engine).lower()
    for k, v in STATIC_COLORS.items():
        if k in eng_lower: return v
    return '#888888'

def clean_engine_name(engine):
    mapping = {'rosfs': 'rosfs', 'rtlex': 'RT-LEX', 'rocksdb': 'RocksDB', 'sqlite': 'SQLite', 'rosbag': 'rosbag', 'mcap': 'MCAP', 'memory': 'Memory'}
    for k, v in mapping.items():
        if k in str(engine).lower(): return v
    return str(engine).capitalize()

# ════════════════════════════════════════════════════════════════
#  Fig 1: Offline Performance & Online Read Latency
# ════════════════════════════════════════════════════════════════
def plot_performance(df, fig_dir):
    df = df.copy()
    for col in ['End2End_Time_s', 'Normal_FPS', 'Avg_Read_Lat_us']:
        df[col] = pd.to_numeric(df[col], errors='coerce')
        
    agg = df.groupby(['Mode', 'Exec_Mode']).agg(
        Time_mean=('End2End_Time_s', 'mean'), Time_std=('End2End_Time_s', 'std'),
        FPS_mean=('Normal_FPS', 'mean'), FPS_std=('Normal_FPS', 'std'),
        RLat_mean=('Avg_Read_Lat_us', 'mean'), RLat_std=('Avg_Read_Lat_us', 'std')
    ).reset_index().fillna(0)
    
    engines_order = ['rtlex', 'memory', 'rocksdb', 'sqlite', 'rosfs', 'mcap', 'rosbag']
    engines = [e for e in engines_order if e in agg['Mode'].unique()]
    x = np.arange(len(engines))
    
    fig, (ax_off, ax_on) = plt.subplots(1, 2, figsize=(9.5, 4.0))
    fig.subplots_adjust(bottom=0.35, top=0.82, wspace=0.35)
    
    ax_off_fps = ax_off.twinx()
    
    fps_x = []
    fps_y = []

    for i, eng in enumerate(engines):
        sub_s = agg[(agg['Mode'] == eng) & (agg['Exec_Mode'] == 'serial')]
        if not sub_s.empty:
            color = get_color(eng)
            time_val = sub_s['Time_mean'].values[0]
            time_err = sub_s['Time_std'].values[0]
            fps_val = sub_s['FPS_mean'].values[0]
            
            ax_off.bar(x[i], time_val, COMPACT_BAR_W, color=color, edgecolor=BAR_EDGE, linewidth=1.5, yerr=time_err, error_kw=ERR_KWARGS, zorder=3)
            
            if time_val > 0:
                ax_off_fps.annotate(f"{time_val:.1f}", xy=(x[i], time_val + time_err), xycoords=ax_off.transData, xytext=(0, 6), textcoords="offset points", ha='center', va='bottom', fontsize=13, fontweight='bold', path_effects=TEXT_PE, zorder=10)

            fps_x.append(x[i])
            fps_y.append(fps_val)

    if fps_x:
        ax_off_fps.plot(fps_x, fps_y, marker='D', markersize=8, linestyle='-', linewidth=2.5, color='#ECA467', markeredgecolor=BAR_EDGE, markeredgewidth=1.2, zorder=5)

    ax_off.set_xticks(x)
    ax_off.set_xticklabels([clean_engine_name(e) for e in engines], rotation=40, ha='right', fontweight='bold')
    ax_off.set_ylabel('End-to-End Time (s)', fontweight='bold')
    
    ax_off_fps.set_ylabel('FPS', color='#ECA467', fontweight='bold')
    ax_off_fps.tick_params(axis='y', labelcolor='#ECA467')
    ax_off_fps.spines['right'].set_visible(True) 
    ax_off.set_xlabel('(a)', labelpad=10, fontweight='bold')

    for i, eng in enumerate(engines):
        sub_c = agg[(agg['Mode'] == eng) & (agg['Exec_Mode'] == 'concurrent_stress_1x')]
        if not sub_c.empty:
            color = get_color(eng)
            lat_val = sub_c['RLat_mean'].values[0]
            lat_err = sub_c['RLat_std'].values[0]
            
            ax_on.bar(x[i], lat_val, COMPACT_BAR_W, color=color, edgecolor=BAR_EDGE, linewidth=1.5, yerr=lat_err, error_kw=ERR_KWARGS, zorder=3)
            
            if lat_val > 0:
                ax_on.annotate(f"{lat_val/1000:.1f}k", xy=(x[i], lat_val + lat_err), xytext=(0, 6), textcoords="offset points", ha='center', va='bottom', fontsize=13, fontweight='bold', path_effects=TEXT_PE, zorder=10)

    ax_on.set_yscale('log')
    ax_on.set_xticks(x)
    ax_on.set_xticklabels([clean_engine_name(e) for e in engines], rotation=40, ha='right', fontweight='bold')
    ax_on.set_ylabel('Avg Read Latency (μs)', fontweight='bold')
    ax_on.set_xlabel('(b)', labelpad=10, fontweight='bold')

    legend_elements = [Patch(facecolor=get_color(eng), edgecolor=BAR_EDGE, label=clean_engine_name(eng)) for eng in engines]
    fps_line = mlines.Line2D([], [], color='#ECA467', marker='D', markeredgecolor=BAR_EDGE, markeredgewidth=1.2, linestyle='-', linewidth=2.5, markersize=8, label='FPS')
    legend_elements.append(fps_line)
    
    leg = fig.legend(handles=legend_elements, loc='upper center', bbox_to_anchor=(0.5, 1.15), ncol=4, columnspacing=1.0)
    for text in leg.get_texts(): text.set_weight('bold')
    
    _save(fig, fig_dir, 'fig1_multislam_perf', extra_artists=(leg,))

# ════════════════════════════════════════════════════════════════
#  Fig 2: Stacked VIO Memory Footprint (Multi-SLAM) - SCALED DOWN
# ════════════════════════════════════════════════════════════════
def plot_memory(df, fig_dir):
    df = df.copy()
    for col in ['Total_Peak_RAM_MB', 'Alpha_RAM_MB', 'Bob_RAM_MB', 'Carol_RAM_MB']:
        df[col] = pd.to_numeric(df[col], errors='coerce')
    
    agg = df[df['Exec_Mode'] == 'concurrent_stress_1x'].groupby('Mode').agg(
        Total_mean=('Total_Peak_RAM_MB', 'mean'), Total_std=('Total_Peak_RAM_MB', 'std'),
        Alpha_mean=('Alpha_RAM_MB', 'mean'),
        Bob_mean=('Bob_RAM_MB', 'mean'),
        Carol_mean=('Carol_RAM_MB', 'mean')
    ).reset_index().fillna(0)
    
    engines_order = ['rtlex', 'memory', 'rocksdb', 'sqlite', 'rosfs', 'mcap', 'rosbag']
    engines = [e for e in engines_order if e in agg['Mode'].unique()]
    x = np.arange(len(engines))
    
    # --- 等比例缩放因子 ---
    SCALE = 0.5 
    
    scaled_rc = {
        'font.size': 16 * SCALE,
        'axes.labelsize': 18 * SCALE,
        'axes.titlesize': 18 * SCALE,
        'xtick.labelsize': 15 * SCALE,
        'ytick.labelsize': 15 * SCALE,
        'legend.fontsize': 14 * SCALE,
        'axes.linewidth': 1.5 * SCALE,
        'xtick.major.width': 1.5 * SCALE,
        'ytick.major.width': 1.5 * SCALE,
        'xtick.major.size': 5 * SCALE,
        'ytick.major.size': 5 * SCALE,
    }

    with plt.rc_context(scaled_rc):
        # 画布尺寸等比例缩小
        fig, ax_mem = plt.subplots(1, 1, figsize=(4.8 * SCALE, 2.8 * SCALE))
        fig.subplots_adjust(bottom=0.38, top=0.82, left=0.20, right=0.95)

        max_mem_val = 0
        
        # 缩小局部特有样式
        local_text_pe = [pe.withStroke(linewidth=3 * SCALE, foreground="white")]
        local_err_kwargs = dict(ecolor='#222222', elinewidth=1.5 * SCALE, capsize=4 * SCALE, capthick=1.5 * SCALE, zorder=6)

        for i, eng in enumerate(engines):
            sub = agg[agg['Mode'] == eng]
            if sub.empty: continue
                
            alpha_val = sub['Alpha_mean'].values[0]
            bob_val = sub['Bob_mean'].values[0]
            carol_val = sub['Carol_mean'].values[0]
            total_val = sub['Total_mean'].values[0]
            err_val = sub['Total_std'].values[0]
            
            stacked_total = alpha_val + bob_val + carol_val
            
            if stacked_total + err_val > max_mem_val:
                max_mem_val = stacked_total + err_val
                
            color = get_color(eng)
            
            ax_mem.bar(x[i], alpha_val, COMPACT_BAR_W, color=color, edgecolor=BAR_EDGE, linewidth=1.5 * SCALE, zorder=3)
            ax_mem.bar(x[i], bob_val, COMPACT_BAR_W, bottom=alpha_val, color=color, hatch='//', edgecolor=BAR_EDGE, linewidth=1.0 * SCALE, zorder=3)
            ax_mem.bar(x[i], carol_val, COMPACT_BAR_W, bottom=alpha_val + bob_val, color=color, hatch='||', edgecolor=BAR_EDGE, linewidth=1.0 * SCALE, zorder=3)
            
            ax_mem.errorbar(x[i], stacked_total, yerr=err_val, fmt='none', **local_err_kwargs)

            mem_str = f'{total_val:.2f}' if total_val < 10 else f'{total_val:.0f}'
            ax_mem.annotate(mem_str, xy=(x[i], stacked_total + err_val), xytext=(0, 6 * SCALE), textcoords="offset points", ha='center', va='bottom', fontsize=13 * SCALE, fontweight='bold', path_effects=local_text_pe, zorder=10)

        ax_mem.set_ylim(bottom=0.03, top=max_mem_val * 3)
        ax_mem.set_yscale('log')
        ax_mem.set_xticks(x)
        ax_mem.set_xticklabels([clean_engine_name(e) for e in engines], rotation=40, ha='right', fontweight='bold')
        
        ax_mem.set_ylabel('Peak Memory (MB)', fontweight='bold')

        robot_legend_elements = [
            Patch(facecolor='#AAAAAA', edgecolor=BAR_EDGE, linewidth=1.5 * SCALE, label='Robot 1'),
            Patch(facecolor='#AAAAAA', hatch='//', edgecolor=BAR_EDGE, linewidth=1.0 * SCALE, label='Robot 2'),
            Patch(facecolor='#AAAAAA', hatch='||', edgecolor=BAR_EDGE, linewidth=1.0 * SCALE, label='Robot 3')
        ]
        leg = ax_mem.legend(handles=robot_legend_elements, loc='lower center', bbox_to_anchor=(0.5, 1.05), ncol=3, fontsize=13 * SCALE)
        for text in leg.get_texts(): text.set_weight('bold')

        _save(fig, fig_dir, 'fig2_multislam_memory', extra_artists=(leg,))

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--csv', default='multislam_benchmark_results.csv', help='Path to Multi-SLAM CSV')
    parser.add_argument('--out_dir', default='figures', help='Output directory for figures')
    args = parser.parse_args()
    
    os.makedirs(args.out_dir, exist_ok=True)
    df = pd.read_csv(args.csv) if os.path.exists(args.csv) else None
    
    if df is not None:
        plot_performance(df, args.out_dir)
        plot_memory(df, args.out_dir)
    else:
        print(f"Error: Could not read {args.csv}")

if __name__ == '__main__':
    main()