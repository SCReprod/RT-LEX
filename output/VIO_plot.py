#!/usr/bin/env python3
"""
Publication-quality visualization for VIO Benchmarks.
Features: 
- PERFECT GAPS: Group width 0.8 (large inter-group gap) and intra-bar ratio 0.9 (small intra-group gap).
- THIN BARS: Achieved through appropriately compressed figsize.
- NO OVERLAP: 'Crash(Engine)' text font size and stroke width specifically reduced to physically fit inside the thin bars.
- STRICT sequential gradient colors from left (RT-LEX) to right.
- 2px Dark edgecolors (#333333) for all bars.
- FIG 2 SCALED DOWN: Memory figure is proportionally scaled down (size, fonts, linewidths).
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

# ════════════════════════════════════════════════════════════════
#  Global Style & Strict Sequential Gradient
# ════════════════════════════════════════════════════════════════

GRADIENT_COLORS = ['#92130D', '#BA5944', '#DE7356', '#ECA467', '#EACA8B', '#8DAF7F', '#357170']
BAR_EDGE = '#333333'
BAR_LW = 1.5 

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
    'xtick.labelsize':    16,           
    'ytick.labelsize':    16,           
    'legend.fontsize':    15,           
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

NUM_PE = [pe.withStroke(linewidth=2.5, foreground="white")]
CRASH_PE = [pe.withStroke(linewidth=1.2, foreground="white")]
ERR_KWARGS = dict(ecolor='#222222', elinewidth=1.5, capsize=4, capthick=1.5, zorder=6)

def _save(fig, fig_dir, name, extra_artists=None):
    bbox_extra = extra_artists if extra_artists else []
    fig.savefig(os.path.join(fig_dir, f'{name}.pdf'), bbox_extra_artists=bbox_extra, bbox_inches='tight')
    plt.close(fig)
    print(f'  saved {name}.pdf')

def _read_csv(path):
    if not os.path.exists(path): return None
    return pd.read_csv(path)

def clean_engine_name(engine):
    mapping = {'rosfs': 'rosfs', 'rtlex': 'RT-LEX', 'rocksdb': 'RocksDB', 'sqlite': 'SQLite', 'rosbag': 'rosbag', 'mcap': 'MCAP', 'baseline': 'Memory'}
    for k, v in mapping.items():
        if k in str(engine).lower(): return v
    return str(engine).capitalize()

# ════════════════════════════════════════════════════════════════
#  Fig 1: VIO I/O Latency (Read vs Write) & FPS
# ════════════════════════════════════════════════════════════════
def plot_vio_io_fps(df, fig_dir):
    df = df.copy()
    df['Avg_Read_Lat_us'] = pd.to_numeric(df['Avg_Read_Lat_us'], errors='coerce')
    df['P99_Write_Lat_us'] = pd.to_numeric(df['P99_Write_Lat_us'], errors='coerce')
    df['FPS'] = pd.to_numeric(df['FPS'], errors='coerce')
    
    agg = df.groupby(['Mode', 'Exec_Mode']).agg(
        RLat_mean=('Avg_Read_Lat_us', 'mean'), RLat_std=('Avg_Read_Lat_us', 'std'),
        WLat_mean=('P99_Write_Lat_us', 'mean'), WLat_std=('P99_Write_Lat_us', 'std'),
        FPS_mean=('FPS', 'mean'), FPS_std=('FPS', 'std'),
        Crash_Count=('Status', lambda x: x.astype(str).str.contains('Crash', case=False).sum())
    ).reset_index().fillna(0)

    engines_in_data = agg['Mode'].unique()
    
    agg_c = agg[agg['Exec_Mode'] == 'concurrent']
    crash_engs = []
    normal_engs = []
    
    for eng in engines_in_data:
        if eng.lower() == 'rtlex': continue
        sub_c = agg_c[agg_c['Mode'] == eng]
        if not sub_c.empty and sub_c['Crash_Count'].values[0] > 0:
            crash_engs.append(eng)
        else:
            normal_engs.append(eng)
            
    normal_engs.sort(key=lambda e: agg_c[agg_c['Mode'] == e]['RLat_mean'].values[0] if not agg_c[agg_c['Mode'] == e].empty else 0, reverse=True)
    crash_engs.sort()
    
    engines_full = ['rtlex'] + normal_engs + crash_engs
    engines_lat = [e for e in engines_full if e.lower() != 'baseline']
    
    n_full = len(engines_full)
    n_lat = len(engines_lat)
    
    GROUP_WIDTH = 0.80
    bar_w_full = GROUP_WIDTH / n_full
    bar_w_lat = GROUP_WIDTH / n_lat

    x_lat = np.arange(3) * 1.3
    labels_lat = ['Serial\nRead', 'Concurrent\nRead', 'Concurrent\nWrite']
    x_fps = np.arange(2) * 1.3
    labels_fps = ['Serial\nMode', 'Concurrent\nMode']

    fig, (ax_lat, ax_fps) = plt.subplots(
        1, 2, 
        figsize=(8.5, 4.0), 
        gridspec_kw={'width_ratios': [3, 2]}
    )
    fig.subplots_adjust(bottom=0.20, top=0.72, left=0.10, right=0.98, wspace=0.45)

    LOG_BOTTOM = 0.05
    CRASH_FONT_SIZE = 14
    BAR_DRAW_RATIO = 0.98

    eng_color_map = {eng: GRADIENT_COLORS[i % len(GRADIENT_COLORS)] for i, eng in enumerate(engines_full)}

    for i, eng in enumerate(engines_lat):
        color = eng_color_map[eng]
        crash_text = f'Crash({clean_engine_name(eng)})'
        crash_x_offset = bar_w_lat * 0.6
        
        sub_s = agg[(agg['Mode'] == eng) & (agg['Exec_Mode'] == 'serial')]
        sub_c = agg[(agg['Mode'] == eng) & (agg['Exec_Mode'] == 'concurrent')]
        
        pos_lat = x_lat + (i - (n_lat - 1) / 2) * bar_w_lat
        
        if not sub_s.empty:
            if sub_s['Crash_Count'].values[0] > 0:
                ax_lat.text(pos_lat[0] + crash_x_offset, LOG_BOTTOM * 1.5, crash_text, rotation=90, ha='left', va='bottom', color=color, fontsize=CRASH_FONT_SIZE, zorder=20, fontweight='bold', path_effects=CRASH_PE)
            else:
                val = sub_s['RLat_mean'].values[0]
                err = sub_s['RLat_std'].values[0]
                if val > 0:
                    ax_lat.bar(pos_lat[0], val, bar_w_lat * BAR_DRAW_RATIO, color=color, edgecolor=BAR_EDGE, linewidth=BAR_LW, yerr=err, error_kw=ERR_KWARGS, zorder=3)
                else:
                    ax_lat.text(pos_lat[0], LOG_BOTTOM * 1.5, '0', ha='center', va='bottom', fontsize=11, zorder=20, color=BAR_EDGE, fontweight='bold', path_effects=NUM_PE)
                
        if not sub_c.empty:
            if sub_c['Crash_Count'].values[0] > 0:
                ax_lat.text(pos_lat[1] + crash_x_offset, LOG_BOTTOM * 1.5, crash_text, rotation=90, ha='left', va='bottom', color=color, fontsize=CRASH_FONT_SIZE, zorder=20, fontweight='bold', path_effects=CRASH_PE)
                ax_lat.text(pos_lat[2] + crash_x_offset, LOG_BOTTOM * 1.5, crash_text, rotation=90, ha='left', va='bottom', color=color, fontsize=CRASH_FONT_SIZE, zorder=20, fontweight='bold', path_effects=CRASH_PE)
            else:
                val_cr = sub_c['RLat_mean'].values[0]
                err_cr = sub_c['RLat_std'].values[0]
                if val_cr > 0:
                    ax_lat.bar(pos_lat[1], val_cr, bar_w_lat * BAR_DRAW_RATIO, color=color, edgecolor=BAR_EDGE, linewidth=BAR_LW, yerr=err_cr, error_kw=ERR_KWARGS, zorder=3)
                else:
                    ax_lat.text(pos_lat[1], LOG_BOTTOM * 1.5, '0', ha='center', va='bottom', fontsize=11, zorder=20, color=BAR_EDGE, fontweight='bold', path_effects=NUM_PE)
                
                val_cw = sub_c['WLat_mean'].values[0]
                err_cw = sub_c['WLat_std'].values[0]
                if val_cw > 0:
                    ax_lat.bar(pos_lat[2], val_cw, bar_w_lat * BAR_DRAW_RATIO, color=color, edgecolor=BAR_EDGE, linewidth=BAR_LW, yerr=err_cw, error_kw=ERR_KWARGS, zorder=3)
                else:
                    ax_lat.text(pos_lat[2], LOG_BOTTOM * 1.5, '0', ha='center', va='bottom', fontsize=11, zorder=20, color=BAR_EDGE, fontweight='bold', path_effects=NUM_PE)

    for i, eng in enumerate(engines_full):
        color = GRADIENT_COLORS[i % len(GRADIENT_COLORS)]
        crash_text = f'Crash({clean_engine_name(eng)})'
        crash_x_offset_fps = bar_w_full * 0.6
        
        sub_s = agg[(agg['Mode'] == eng) & (agg['Exec_Mode'] == 'serial')]
        sub_c = agg[(agg['Mode'] == eng) & (agg['Exec_Mode'] == 'concurrent')]
        
        pos_fps = x_fps + (i - (n_full - 1) / 2) * bar_w_full
        
        if not sub_s.empty:
            if sub_s['Crash_Count'].values[0] > 0:
                ax_fps.text(pos_fps[0] + crash_x_offset_fps, 2, crash_text, rotation=90, ha='left', va='bottom', color=color, fontsize=CRASH_FONT_SIZE, zorder=20, fontweight='bold', path_effects=CRASH_PE)
            else:
                ax_fps.bar(pos_fps[0], sub_s['FPS_mean'].values[0], bar_w_full * BAR_DRAW_RATIO, color=color, edgecolor=BAR_EDGE, linewidth=BAR_LW, yerr=sub_s['FPS_std'].values[0], error_kw=ERR_KWARGS, zorder=3)
                
        if not sub_c.empty:
            if sub_c['Crash_Count'].values[0] > 0:
                ax_fps.text(pos_fps[1] + crash_x_offset_fps, 2, crash_text, rotation=90, ha='left', va='bottom', color=color, fontsize=CRASH_FONT_SIZE, zorder=20, fontweight='bold', path_effects=CRASH_PE)
            else:
                ax_fps.bar(pos_fps[1], sub_c['FPS_mean'].values[0], bar_w_full * BAR_DRAW_RATIO, color=color, edgecolor=BAR_EDGE, linewidth=BAR_LW, yerr=sub_c['FPS_std'].values[0], error_kw=ERR_KWARGS, zorder=3)

    ax_lat.set_xlim(-0.55, 3.15)
    ax_fps.set_xlim(-0.55, 1.85)

    max_lat = ax_lat.get_ylim()[1]
    ax_lat.set_ylim(bottom=LOG_BOTTOM, top=max_lat * 5)

    ax_lat.set_yscale('log')
    
    ax_lat.set_xticks(x_lat)
    ax_lat.set_xticklabels(labels_lat, fontweight='bold', fontsize=18)
    ax_lat.set_ylabel('I/O Latency (\u03bcs)', fontweight='bold', fontsize=20)
    ax_lat.set_xlabel('(a)', labelpad=10, fontweight='bold', fontsize=20)
    ax_lat.tick_params(axis='y', labelsize=18)
    
    ax_fps.set_xticks(x_fps)
    ax_fps.set_xticklabels(labels_fps, fontweight='bold', fontsize=18)
    ax_fps.set_ylabel('End-to-End VIO FPS', fontweight='bold', fontsize=20)
    ax_fps.set_xlabel('(b)', labelpad=10, fontweight='bold', fontsize=20)
    ax_fps.tick_params(axis='y', labelsize=18)

    legend_elements = [Patch(facecolor=GRADIENT_COLORS[i % len(GRADIENT_COLORS)], edgecolor=BAR_EDGE, linewidth=BAR_LW, label=clean_engine_name(eng)) for i, eng in enumerate(engines_full)]
    
    leg = fig.legend(handles=legend_elements, loc='upper center', bbox_to_anchor=(0.5, 1.0), ncol=4, columnspacing=1.0, fontsize=16)
    for text in leg.get_texts(): text.set_weight('bold')
    
    _save(fig, fig_dir, 'fig1_vio_latency_fps', extra_artists=(leg,))

# ════════════════════════════════════════════════════════════════
#  Fig 2: VIO Memory Footprint (SCALED DOWN)
# ════════════════════════════════════════════════════════════════
def plot_vio_memory(df, fig_dir):
    df = df.copy()
    df['Engine_RAM_MB'] = pd.to_numeric(df['Engine_RAM_MB'], errors='coerce')
    
    agg = df.groupby('Mode').agg(
        Mem_mean=('Engine_RAM_MB', 'mean'), Mem_std=('Engine_RAM_MB', 'std')
    ).reset_index().fillna(0)
    
    engines_in_data = agg['Mode'].unique()
    
    crash_engs = []
    normal_engs = []
    for eng in engines_in_data:
        if eng.lower() == 'rtlex': continue
        has_crash = df[df['Mode'] == eng]['Status'].astype(str).str.contains('Crash', case=False).any()
        if has_crash:
            crash_engs.append(eng)
        else:
            normal_engs.append(eng)
            
    normal_engs.sort(key=lambda e: agg[agg['Mode'] == e]['Mem_mean'].values[0], reverse=True)
    crash_engs.sort()
    
    engines = ['rtlex'] + normal_engs + crash_engs
    x = np.arange(len(engines))
    
    # --- 等比例缩放因子 ---
    SCALE = 1.0
    
    # 局部应用缩小后的字体和线宽设置，避免影响图一
    scaled_rc = {
        'font.size': 16 * SCALE,
        'axes.labelsize': 18 * SCALE,
        'axes.titlesize': 18 * SCALE,
        'xtick.labelsize': 16 * SCALE,
        'ytick.labelsize': 16 * SCALE,
        'axes.linewidth': 1.5 * SCALE,
        'xtick.major.width': 1.5 * SCALE,
        'ytick.major.width': 1.5 * SCALE,
        'xtick.major.size': 5 * SCALE,
        'ytick.major.size': 5 * SCALE,
    }
    
    with plt.rc_context(scaled_rc):
        # 画布尺寸等比例缩小
        fig, ax_mem = plt.subplots(1, 1, figsize=(5.0 * SCALE, 3.2 * SCALE))
        fig.subplots_adjust(bottom=0.28, top=0.90, left=0.20, right=0.95)

        max_mem_val = 0
        
        # 针对小图按比例缩小文字白边描边和误差线粗细
        local_num_pe = [pe.withStroke(linewidth=2.5 * SCALE, foreground="white")]
        local_crash_pe = [pe.withStroke(linewidth=1.2 * SCALE, foreground="white")]
        local_err_kwargs = dict(ecolor='#222222', elinewidth=1.5 * SCALE, capsize=4 * SCALE, capthick=1.5 * SCALE, zorder=6)

        for i, eng in enumerate(engines):
            sub = agg[agg['Mode'] == eng]
            if sub.empty: continue
                
            y_mem = sub['Mem_mean'].values[0]
            err_mem = sub['Mem_std'].values[0]
            
            if y_mem + err_mem > max_mem_val:
                max_mem_val = y_mem + err_mem
                
            color = GRADIENT_COLORS[i % len(GRADIENT_COLORS)]
            
            if y_mem > 0:
                ax_mem.bar(x[i], y_mem, 0.65, color=color, edgecolor=BAR_EDGE, linewidth=BAR_LW * SCALE, yerr=err_mem, error_kw=local_err_kwargs, zorder=3)
                mem_str = f'{y_mem:.2f}' if y_mem < 10 else f'{y_mem:.0f}'
                # 悬浮数字字号等比缩小 (12 -> 8.4)
                ax_mem.annotate(mem_str, xy=(x[i], y_mem + err_mem), xytext=(0, 4 * SCALE), textcoords="offset points", ha='center', va='bottom', fontsize=12 * SCALE, fontweight='bold', path_effects=local_num_pe, zorder=20)
            else:
                crash_text = f'Crash({clean_engine_name(eng)})'
                # Crash文字字号等比缩小 (20 -> 14)
                ax_mem.text(x[i], 0.05, crash_text, rotation=90, ha='center', va='bottom', color='#92130D', fontsize=20 * SCALE, zorder=20, fontweight='bold', path_effects=local_crash_pe)

        ax_mem.set_ylim(bottom=0.03, top=max_mem_val * 3)
        ax_mem.set_yscale('log')
        ax_mem.set_xticks(x)
        ax_mem.set_xticklabels([clean_engine_name(e) for e in engines], rotation=35, ha='right', fontweight='bold')
        ax_mem.set_ylabel('Peak Memory (MB)', fontweight='bold')

        _save(fig, fig_dir, 'fig2_vio_memory')

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--csv', default='vio_benchmark_results.csv', help='Path to VIO benchmark CSV')
    parser.add_argument('--out_dir', default='figures', help='Output directory for figures')
    args = parser.parse_args()
    
    os.makedirs(args.out_dir, exist_ok=True)
    df = _read_csv(args.csv)
    if df is not None:
        plot_vio_io_fps(df, args.out_dir)
        plot_vio_memory(df, args.out_dir)
    else:
        print(f"Error: Could not read {args.csv}")

if __name__ == '__main__':
    main()