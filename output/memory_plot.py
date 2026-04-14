#!/usr/bin/env python3
"""
Publication-quality visualization: Memory Footprint (1x3 Hybrid Chart).
Jumbo Font Version: Optimized for 2.5x downscaling in IEEE/ACM double-column LaTeX.
Fixes: 
1. Fixed text overlap in subplot (b) by grouping high memory bars (>10000MB) 
   under a single dashed baseline with a unified label.
"""

import argparse
import os
import numpy as np
import pandas as pd
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
import matplotlib.patheffects as pe
from matplotlib.ticker import FixedLocator
import matplotlib.lines as mlines

# ════════════════════════════════════════════════════════════════
#  Global Style & Strict Sequential Palette
# ════════════════════════════════════════════════════════════════

ENGINE_ORDER = ['rtlex', 'memory', 'rocksdb', 'rosfs', 'sqlite', 'rosbag', 'mcap']
ENGINE_LABELS = ['RT-LEX', 'Memory', 'RocksDB', 'rosfs', 'SQLite', 'rosbag', 'MCAP']

GRADIENT_COLORS = [
    '#92130D', '#BA5944', '#DE7356', '#ECA467', '#EACA8B', '#8DAF7F', '#357170'
]
MARKERS = ['*', 'X', 'v', 'D', '^', 's', 'o']

BAR_EDGE = '#333333'
BAR_LW = 3.0  

scaled_rc = {
    'font.family':        'serif',
    'font.serif':         ['Times New Roman', 'Times', 'DejaVu Serif'],
    'mathtext.fontset':   'stix',
    'font.weight':        'bold',
    'axes.labelweight':   'bold',
    'axes.titleweight':   'bold',
    'font.size':          28,   
    'axes.labelsize':     36,   
    'xtick.labelsize':    28,   
    'ytick.labelsize':    28,
    'axes.linewidth':     3.0,
    'xtick.major.width':  3.0,
    'ytick.major.width':  3.0,
    'xtick.major.size':   10,
    'ytick.major.size':   10,
    'xtick.direction':    'in',
    'ytick.direction':    'in',
    'axes.grid':          True,
    'grid.alpha':         0.4,
    'grid.linestyle':     '--',
    'axes.spines.top':    False,
    'axes.spines.right':  False,
    'lines.linewidth':    5.0,  
    'lines.markersize':   16,   
}

local_num_pe = [pe.withStroke(linewidth=5.0, foreground="white")]

# ════════════════════════════════════════════════════════════════
#  Data Extraction
# ════════════════════════════════════════════════════════════════
def extract_memory_stats(df_sub, eng, dataset_type):
    if df_sub.empty: return 0, 0
    if dataset_type == 'vio':
        col = 'Engine_RAM_MB'
    elif dataset_type == 'slam':
        col = 'Total_Peak_RAM_MB'
    elif dataset_type == 'ab3dmot':
        col = 'Peak_RAM_MB' if eng == 'rosfs' else 'Engine_RAM_MB'
    else: return 0, 0
        
    s = pd.to_numeric(df_sub[col], errors='coerce').dropna()
    if len(s) == 0: return 0, 0
    return s.mean(), (s.std(ddof=1) if len(s) > 1 else 0)

def format_val(val):
    if val < 1:
        return f'{val:.2f}'
    elif val < 100:
        return f'{val:.1f}'
    else:
        return f'{val:.0f}'

# ════════════════════════════════════════════════════════════════
#  Plotting Logic
# ════════════════════════════════════════════════════════════════
def plot_memory_combined_hybrid(df_vio, df_slam, df_ab3dmot, fig_dir):
    with plt.rc_context(scaled_rc):
        fig, axes = plt.subplots(1, 3, figsize=(18.0, 5.0))
        fig.subplots_adjust(bottom=0.28, top=0.82, wspace=0.28)
        x_indices = np.arange(len(ENGINE_ORDER))

        # ─── (a) VIO (Bar Chart) ───
        df_vio = df_vio.copy()
        df_vio['Mode'] = df_vio['Mode'].astype(str).str.strip().str.lower().replace({'baseline': 'memory'})
        ax_vio = axes[0]
        max_vio = 0.1
        
        for i, eng in enumerate(ENGINE_ORDER):
            sub = df_vio[(df_vio['Mode'] == eng) & (df_vio['Exec_Mode'].str.contains('concurrent', case=False, na=False))]
            has_crash = sub['Status'].astype(str).str.contains('Crash|Timeout', case=False).any() if not sub.empty else True
            
            if not sub.empty and not has_crash:
                y_mem = sub['Engine_RAM_MB'].mean()
                max_vio = max(max_vio, y_mem)
                ax_vio.bar(x_indices[i], y_mem, 0.7, color=GRADIENT_COLORS[i], edgecolor=BAR_EDGE, linewidth=BAR_LW, zorder=3)
                ax_vio.annotate(format_val(y_mem), xy=(x_indices[i], y_mem), xytext=(0, 6), textcoords="offset points", ha='center', va='bottom', fontsize=22, path_effects=local_num_pe, zorder=20)
            elif has_crash:
                ax_vio.text(x_indices[i], 0.08, 'Crash/OOM', rotation=90, ha='center', va='bottom', color=GRADIENT_COLORS[i], fontsize=24, zorder=20, fontweight='bold', path_effects=local_num_pe)

        ax_vio.set_yscale('log')
        ax_vio.set_ylim(0.04, max_vio * 12)
        ax_vio.set_xticks(x_indices)
        ax_vio.set_xticklabels(ENGINE_LABELS, rotation=45, ha='right', fontweight='bold')
        ax_vio.set_ylabel('Memory (MB)', fontweight='bold', fontsize=34)
        ax_vio.set_xlabel("(a)", fontweight='bold', labelpad=15)

        # ─── (b) SLAM (Bar Chart) ───
        df_slam = df_slam.copy()
        df_slam['Mode'] = df_slam['Mode'].astype(str).str.strip().str.lower().replace({'baseline': 'memory'})
        ax_slam = axes[1]
        max_slam = 0.1
        
        high_y_vals = [] # 记录超级高柱，用于统一画线
        
        for i, eng in enumerate(ENGINE_ORDER):
            sub = df_slam[(df_slam['Mode'] == eng) & (df_slam['Exec_Mode'].str.contains('concurrent_stress_1x', case=False, na=False))]
            has_crash = sub['Status'].astype(str).str.contains('Crash|Timeout', case=False).any() if not sub.empty else True
            
            if not sub.empty and not has_crash:
                y_mem = sub['Total_Peak_RAM_MB'].mean()
                max_slam = max(max_slam, y_mem)
                ax_slam.bar(x_indices[i], y_mem, 0.7, color=GRADIENT_COLORS[i], edgecolor=BAR_EDGE, linewidth=BAR_LW, zorder=3)
                
                # 【核心修复】：极大值不单独标数字，存入数组
                if y_mem > 10000:
                    high_y_vals.append(y_mem)
                else:
                    ax_slam.annotate(format_val(y_mem), xy=(x_indices[i], y_mem), xytext=(0, 6), textcoords="offset points", ha='center', va='bottom', fontsize=22, path_effects=local_num_pe, zorder=20)
            elif has_crash:
                ax_slam.text(x_indices[i], 0.5, 'Crash/OOM', rotation=90, ha='center', va='bottom', color=GRADIENT_COLORS[i], fontsize=24, zorder=20, fontweight='bold', path_effects=local_num_pe)

        # 【核心修复】：统一画基准线并标注均值
        if high_y_vals:
            avg_high = np.mean(high_y_vals)
            ax_slam.axhline(y=avg_high, color='#444444', linestyle='--', linewidth=3.0, zorder=10)
            ax_slam.annotate(f'~{avg_high:.0f}', xy=(3.5, avg_high), xytext=(0, 8), textcoords="offset points", ha='center', va='bottom', fontsize=24, fontweight='bold', path_effects=local_num_pe, zorder=20)

        ax_slam.set_yscale('log')
        ax_slam.set_ylim(0.1, max_slam * 12)
        ax_slam.set_xticks(x_indices)
        ax_slam.set_xticklabels(ENGINE_LABELS, rotation=45, ha='right', fontweight='bold')
        ax_slam.set_xlabel("(b)", fontweight='bold', labelpad=15)

        # ─── (c) AB3DMOT (Line Chart) ───
        df_ab3dmot = df_ab3dmot.copy()
        df_ab3dmot['Engine'] = df_ab3dmot['Engine'].astype(str).str.strip().str.lower().replace({'baseline': 'memory'})
        
        ax_line = axes[2]
        thread_ticks = sorted(pd.to_numeric(df_ab3dmot['Threads'], errors='coerce').dropna().unique())
        
        for i, eng in enumerate(ENGINE_ORDER):
            sub = df_ab3dmot[(df_ab3dmot['Engine'] == eng) & (df_ab3dmot['Exec_Mode'].str.contains('concurrent', case=False, na=False))].sort_values('Threads')
            if sub.empty: continue
            
            x_vals = []
            y_vals = []
            
            for t in thread_ticks:
                sub_t = sub[sub['Threads'] == t]
                if not sub_t.empty:
                    has_crash = sub_t['Status'].astype(str).str.contains('Crash|Timeout', case=False).any()
                    if not has_crash:
                        y_mean, _ = extract_memory_stats(sub_t, eng, 'ab3dmot')
                        if y_mean > 0:
                            x_vals.append(t)
                            y_vals.append(y_mean)
            
            if x_vals and y_vals:
                ax_line.plot(x_vals, y_vals, color=GRADIENT_COLORS[i], marker=MARKERS[i], zorder=4)

        ax_line.set_yscale('linear')
        ax_line.set_ylim(0, 450)
        ax_line.yaxis.set_major_locator(FixedLocator([0, 100, 200, 300, 400]))
        
        ax_line.set_xticks(thread_ticks)
        ax_line.set_xticklabels([f'{int(t)}' for t in thread_ticks], fontweight='bold')
        ax_line.set_xlabel("(c)", fontweight='bold', labelpad=15)

        fig.align_xlabels(axes)

        # ─── Global Legend ───
        legend_elements = []
        for i in range(len(ENGINE_ORDER)):
            element = mlines.Line2D([], [], color=GRADIENT_COLORS[i], marker=MARKERS[i], 
                                    markersize=18, linewidth=4, label=ENGINE_LABELS[i])
            legend_elements.append(element)
            
        leg = fig.legend(handles=legend_elements, loc='upper center', bbox_to_anchor=(0.5, 1.05), 
                         ncol=len(ENGINE_ORDER), frameon=False, fontsize=24, columnspacing=1.2)
        for text in leg.get_texts(): text.set_weight('bold')

        fig.savefig(os.path.join(fig_dir, 'fig_memory_combined.pdf'), bbox_inches='tight')
        plt.close(fig)
        print(f"  saved fig_memory_combined.pdf (Merged Label Layout)")

if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--vio_csv', default='vio_results.csv')
    parser.add_argument('--slam_csv', default='slam_results.csv')
    parser.add_argument('--ab3dmot_csv', default='ab3dmot_stress_results.csv')
    parser.add_argument('--out_dir', default='figures')
    args = parser.parse_args()
    os.makedirs(args.out_dir, exist_ok=True)

    df_vio = pd.read_csv(args.vio_csv) if os.path.exists(args.vio_csv) else pd.DataFrame()
    df_slam = pd.read_csv(args.slam_csv) if os.path.exists(args.slam_csv) else pd.DataFrame()
    df_ab3dmot = pd.read_csv(args.ab3dmot_csv) if os.path.exists(args.ab3dmot_csv) else pd.DataFrame()

    if not df_vio.empty and not df_slam.empty and not df_ab3dmot.empty:
        plot_memory_combined_hybrid(df_vio, df_slam, df_ab3dmot, args.out_dir)