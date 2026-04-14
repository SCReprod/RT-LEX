#!/usr/bin/env python3
"""
Bench02 可视化脚本
风格参考 benchmark_driver/scripts/vis.py
"""

import pandas as pd
import matplotlib.pyplot as plt
import matplotlib.ticker as ticker
import matplotlib.lines as mlines
import numpy as np
import glob
import os

# ================= 配置区 =================
ENGINES_TO_PLOT = [
    'rtlex',
    'rocksdb',
    'mcap',
    'rosbag',
    'rosfs',
    # 'sqlite',
]

RESULTS_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "output")
OUTPUT_FILE = 'bench02_visualization.pdf'

# ================= 样式配置 (原始风格: 灰度 + hatch) =================
STYLES = {
    'rtlex':   {'hatch': '///', 'color': '#404040', 'marker': 'o', 'ls': '-'},
    'rocksdb': {'hatch': '...', 'color': '#808080', 'marker': 's', 'ls': '--'},
    'sqlite':  {'hatch': 'xxx', 'color': '#B0B0B0', 'marker': '^', 'ls': ':'},
    'mcap':    {'hatch': '\\\\','color': '#D0D0D0', 'marker': 'D', 'ls': '-.'},
    'rosbag':  {'hatch': '---', 'color': '#C0C0C0', 'marker': 'v', 'ls': (0, (5, 5))},
    'rosfs':   {'hatch': '++',  'color': '#E0E0E0', 'marker': '*', 'ls': (0, (3, 1, 1, 1))}
}
DEFAULT_STYLE = {'hatch': '', 'color': '#999999', 'marker': 'x', 'ls': '-'}

plt.rcParams.update({
    'font.family': 'serif',
    'font.serif': ['Times New Roman'],
    'font.size': 11,
    'figure.dpi': 300,
    'axes.linewidth': 1.0,
})

def get_style(engine):
    eng_lower = engine.lower()
    for k, v in STYLES.items():
        if k in eng_lower:
            return v
    return DEFAULT_STYLE

def load_data():
    """加载所有配置的 engine 的 CSV 数据"""
    all_dfs = []
    csv_files = glob.glob(os.path.join(RESULTS_DIR, '*.csv'))
    
    if not csv_files:
        print(f"No CSV files found in {RESULTS_DIR}")
        return None
    
    print(f"Found {len(csv_files)} CSV files")
    
    for f in csv_files:
        try:
            if os.path.getsize(f) == 0:
                continue
            
            basename = os.path.basename(f)
            engine_name = basename.split('_')[0].lower()
            
            if engine_name not in [e.lower() for e in ENGINES_TO_PLOT]:
                continue
            
            df = pd.read_csv(f)
            df.columns = [c.strip() for c in df.columns]
            
            if 'Engine' in df.columns:
                df['Engine'] = df['Engine'].str.lower()
            
            all_dfs.append(df)
            print(f"  Loaded: {basename} ({len(df)} rows)")
            
        except Exception as e:
            print(f"  Error loading {f}: {e}")
    
    if not all_dfs:
        return None
    
    df = pd.concat(all_dfs, ignore_index=True)
    
    # 提取线程数
    def get_threads(op):
        if pd.isna(op) or not isinstance(op, str):
            return 0
        if '-T' in op:
            try:
                return int(op.split('-T')[1].split('_')[0])
            except:
                return 0
        if '-R' in op:
            try:
                return int(op.split('-R')[1])
            except:
                return 0
        return 0
    
    df['Threads'] = df['Operation'].apply(get_threads)
    df = df.dropna(subset=['Engine', 'WorkloadType'])
    
    return df

def get_sorted_engines(engines):
    """排序 engines，确保 rtlex 在最前"""
    engines = [e for e in engines if pd.notna(e) and isinstance(e, str)]
    engines = sorted(engines)
    if 'rtlex' in engines:
        engines.remove('rtlex')
        engines.insert(0, 'rtlex')
    return engines

def set_axis_style(ax, title_text, y_label, log_scale=False):
    """设置坐标轴样式，标题在图下方"""
    ax.set_ylabel(y_label)
    if log_scale:
        ax.set_yscale('log')
        ax.yaxis.set_minor_locator(ticker.LogLocator(base=10.0, subs='auto', numticks=10))
    ax.grid(True, which='major', linestyle='--', alpha=0.5)
    ax.set_title("")
    ax.text(0.5, -0.32, title_text, transform=ax.transAxes,
            ha='center', va='top', fontweight='bold', fontsize=11)

def plot_bar(ax, df, metric, y_label, title):
    """绘制 WriteOnly 柱状图 (原始风格: 白底黑边 + hatch)"""
    data = df[df['Operation'] == 'WriteOnly']
    if data.empty:
        ax.text(0.5, 0.5, "No Data", ha='center', va='center', transform=ax.transAxes)
        set_axis_style(ax, title, y_label)
        return
    
    # 按 engine 聚合
    agg = data.groupby('Engine')[metric].mean()
    engines = get_sorted_engines(agg.index.tolist())
    
    x = np.arange(len(engines))
    for i, eng in enumerate(engines):
        style = get_style(eng)
        ax.bar(x[i], agg[eng], width=0.6, color='white', edgecolor='black', hatch=style['hatch'])
    
    ax.set_xticks(x)
    ax.set_xticklabels(engines, rotation=20, ha='right')
    set_axis_style(ax, title, y_label)

def plot_lines(ax, df, mode_kw, workload_type, metric, y_label, title, use_log=False):
    """绘制折线图 (原始风格: 灰度色 + 白底黑边 marker)"""
    # 筛选数据
    mask = df['Operation'].str.contains(mode_kw, na=False) & (df['WorkloadType'] == workload_type)
    data = df[mask].copy()
    
    if data.empty:
        ax.text(0.5, 0.5, "No Data", ha='center', va='center', transform=ax.transAxes)
        set_axis_style(ax, title, y_label)
        return
    
    engines = get_sorted_engines(data['Engine'].unique())
    
    # 检查是否需要单位转换 (us -> ms)
    max_val = data[metric].max()
    need_convert = ('Lat' in metric) and (max_val > 10000)
    actual_y_label = y_label.replace('(μs)', '(ms)') if need_convert else y_label
    
    print(f"\n[{title}]")
    
    for eng in engines:
        eng_data = data[data['Engine'] == eng]
        # 按线程数聚合（跨 dataset 平均）
        grouped = eng_data.groupby('Threads')[metric].mean()
        threads = grouped.index.values
        values = grouped.values.copy()
        
        # 排序
        sort_idx = np.argsort(threads)
        threads = threads[sort_idx]
        values = values[sort_idx]
        
        print(f"  {eng}: threads={list(threads)}, {metric}={[f'{v:.1f}' for v in values]}")
        
        if need_convert:
            values = values / 1000.0
        
        style = get_style(eng)
        ax.plot(threads, values, 
                label=eng,
                color=style['color'], 
                marker=style['marker'], 
                linestyle=style['ls'],
                linewidth=1.5,
                markersize=6,
                markerfacecolor='white',
                markeredgecolor='black')
    
    ax.set_xlabel('Threads')
    
    # 设置 x 轴刻度
    all_threads = sorted(data['Threads'].unique())
    ax.set_xticks(all_threads)
    ax.set_xticklabels(all_threads)
    
    set_axis_style(ax, title, actual_y_label, use_log)

def create_legend(fig, engines):
    """创建全局图例 (原始风格)"""
    handles = []
    sorted_engines = get_sorted_engines(list(engines))
    
    for eng in sorted_engines:
        style = get_style(eng)
        h = mlines.Line2D([], [], color=style['color'], marker=style['marker'],
                          linestyle=style['ls'], label=eng, markersize=10,
                          markerfacecolor='white', markeredgecolor='black')
        handles.append(h)
    
    fig.legend(handles=handles, loc='upper center', bbox_to_anchor=(0.5, 0.99),
               ncol=len(engines), frameon=False, fontsize=12)

def main():
    print(f"Engines to plot: {ENGINES_TO_PLOT}")
    
    df = load_data()
    if df is None:
        print("No data loaded.")
        return
    
    engines = df['Engine'].unique()
    print(f"\nEngines in data: {list(engines)}")
    
    # 创建 7x4 图表
    fig, axes = plt.subplots(7, 4, figsize=(18, 28))
    
    # Row 1: Write 指标
    plot_bar(axes[0,0], df, 'Throughput(MB/s)', 'MB/s', '(a) Write Bandwidth')
    plot_bar(axes[0,1], df, 'IOPS', 'IOPS', '(b) Write IOPS')
    plot_bar(axes[0,2], df, 'AvgCPU(%)', 'CPU (%)', '(c) Write Avg CPU')
    plot_bar(axes[0,3], df, 'PeakMem(MB)', 'Memory (MB)', '(d) Write Peak Memory')
    
    # Row 2: ReadOnly - LoopClosure
    plot_lines(axes[1,0], df, 'ReadOnly', 'LoopClosure', 'IOPS', 'IOPS', '(e) ReadOnly IOPS - Loop', use_log=True)
    plot_lines(axes[1,1], df, 'ReadOnly', 'LoopClosure', 'Lat_Avg(us)', 'Latency (μs)', '(f) ReadOnly AvgLat - Loop', use_log=True)
    plot_lines(axes[1,2], df, 'ReadOnly', 'LoopClosure', 'Lat_P99(us)', 'Latency (μs)', '(g) ReadOnly P99Lat - Loop', use_log=True)
    plot_lines(axes[1,3], df, 'ReadOnly', 'LoopClosure', 'AvgCPU(%)', 'CPU (%)', '(h) ReadOnly CPU - Loop', use_log=False)
    
    # Row 3: ReadOnly - RandomRange
    plot_lines(axes[2,0], df, 'ReadOnly', 'RandomRange', 'IOPS', 'IOPS', '(i) ReadOnly IOPS - Random', use_log=True)
    plot_lines(axes[2,1], df, 'ReadOnly', 'RandomRange', 'Lat_Avg(us)', 'Latency (μs)', '(j) ReadOnly AvgLat - Random', use_log=True)
    plot_lines(axes[2,2], df, 'ReadOnly', 'RandomRange', 'Lat_P99(us)', 'Latency (μs)', '(k) ReadOnly P99Lat - Random', use_log=True)
    plot_lines(axes[2,3], df, 'ReadOnly', 'RandomRange', 'AvgCPU(%)', 'CPU (%)', '(l) ReadOnly CPU - Random', use_log=False)
    
    # Row 4: ReadOnly - RecentWindow
    plot_lines(axes[3,0], df, 'ReadOnly', 'RecentWindow', 'IOPS', 'IOPS', '(m) ReadOnly IOPS - Recent', use_log=True)
    plot_lines(axes[3,1], df, 'ReadOnly', 'RecentWindow', 'Lat_Avg(us)', 'Latency (μs)', '(n) ReadOnly AvgLat - Recent', use_log=True)
    plot_lines(axes[3,2], df, 'ReadOnly', 'RecentWindow', 'Lat_P99(us)', 'Latency (μs)', '(o) ReadOnly P99Lat - Recent', use_log=True)
    plot_lines(axes[3,3], df, 'ReadOnly', 'RecentWindow', 'AvgCPU(%)', 'CPU (%)', '(p) ReadOnly CPU - Recent', use_log=False)
    
    # Row 5: Mixed - Throughput (all 3 workloads) + IOPS Loop
    plot_lines(axes[4,0], df, 'Mixed', 'LoopClosure', 'Throughput(MB/s)', 'MB/s', '(q) Mixed Tput - Loop', use_log=False)
    plot_lines(axes[4,1], df, 'Mixed', 'RandomRange', 'Throughput(MB/s)', 'MB/s', '(r) Mixed Tput - Random', use_log=False)
    plot_lines(axes[4,2], df, 'Mixed', 'RecentWindow', 'Throughput(MB/s)', 'MB/s', '(s) Mixed Tput - Recent', use_log=False)
    plot_lines(axes[4,3], df, 'Mixed', 'LoopClosure', 'IOPS', 'IOPS', '(t) Mixed IOPS - Loop', use_log=False)
    
    # Row 6: Mixed - IOPS (Random, Recent) + P99 Latency (Loop, Random)
    plot_lines(axes[5,0], df, 'Mixed', 'RandomRange', 'IOPS', 'IOPS', '(u) Mixed IOPS - Random', use_log=False)
    plot_lines(axes[5,1], df, 'Mixed', 'RecentWindow', 'IOPS', 'IOPS', '(v) Mixed IOPS - Recent', use_log=False)
    plot_lines(axes[5,2], df, 'Mixed', 'LoopClosure', 'Lat_P99(us)', 'Latency (μs)', '(w) Mixed P99Lat - Loop', use_log=True)
    plot_lines(axes[5,3], df, 'Mixed', 'RandomRange', 'Lat_P99(us)', 'Latency (μs)', '(x) Mixed P99Lat - Random', use_log=True)
    
    # Row 7: Mixed - P99 Latency (Recent) + CPU (all 3 workloads)
    plot_lines(axes[6,0], df, 'Mixed', 'RecentWindow', 'Lat_P99(us)', 'Latency (μs)', '(y) Mixed P99Lat - Recent', use_log=True)
    plot_lines(axes[6,1], df, 'Mixed', 'LoopClosure', 'AvgCPU(%)', 'CPU (%)', '(z) Mixed CPU - Loop', use_log=False)
    plot_lines(axes[6,2], df, 'Mixed', 'RandomRange', 'AvgCPU(%)', 'CPU (%)', '(aa) Mixed CPU - Random', use_log=False)
    plot_lines(axes[6,3], df, 'Mixed', 'RecentWindow', 'AvgCPU(%)', 'CPU (%)', '(ab) Mixed CPU - Recent', use_log=False)
    
    create_legend(fig, engines)
    
    plt.tight_layout()
    plt.subplots_adjust(top=0.95, bottom=0.06, hspace=0.45, wspace=0.3)
    
    output_path = os.path.join(RESULTS_DIR, OUTPUT_FILE)
    print(f"\nSaving to {output_path}")
    fig.savefig(output_path, format='pdf', bbox_inches='tight', dpi=300)
    
    png_path = output_path.replace('.pdf', '.png')
    fig.savefig(png_path, format='png', bbox_inches='tight', dpi=150)
    print(f"Saved PNG: {png_path}")
    print("Done!")

if __name__ == "__main__":
    main()
