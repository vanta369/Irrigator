#!/usr/bin/env python3
"""Plot irrigation data from the firmware's log.csv file.

Assumptions:
- Input is the main firmware's CSV format and timestamps use local RTC time.
- Estimated water volume is pump seconds multiplied by the measured pump
  flow rate supplied with --flow; it is not a direct flow-meter reading.
"""

import argparse
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.dates as mdates
import matplotlib.pyplot as plt
import pandas as pd


REQUIRED_COLUMNS = {
    "timestamp",
    "moisture_pct",
    "ph",
    "air_temp_c",
    "humidity_pct",
    "battery_v",
    "pump_sec",
}


def parse_arguments():
    parser = argparse.ArgumentParser(
        description="Create irrigation graphs and a daily summary from log.csv."
    )
    parser.add_argument("--input", type=Path, default=Path("log.csv"),
                        help="Input CSV path (default: log.csv)")
    parser.add_argument("--output-dir", type=Path, default=Path("."),
                        help="Directory for PNG files and daily_summary.csv")
    parser.add_argument("--flow", type=float, required=True,
                        help="Pump flow rate in mL/s")
    parser.add_argument("--dry", type=float, default=35.0,
                        help="Dry threshold in percent (default: 35)")
    parser.add_argument("--wet", type=float, default=60.0,
                        help="Wet threshold in percent (default: 60)")
    args = parser.parse_args()
    if args.flow < 0:
        parser.error("--flow must be zero or greater")
    if not 0 <= args.dry <= 100 or not 0 <= args.wet <= 100:
        parser.error("--dry and --wet must be from 0 to 100")
    if args.dry >= args.wet:
        parser.error("--dry must be less than --wet")
    return args


def load_log(path):
    if not path.is_file():
        raise FileNotFoundError(f"Input CSV does not exist: {path}")
    frame = pd.read_csv(path)
    missing = REQUIRED_COLUMNS.difference(frame.columns)
    if missing:
        raise ValueError(f"CSV is missing required columns: {', '.join(sorted(missing))}")
    if frame.empty:
        raise ValueError("CSV contains no data rows")

    frame["timestamp"] = pd.to_datetime(frame["timestamp"], errors="coerce")
    if frame["timestamp"].isna().all():
        raise ValueError("CSV has no valid timestamps")
    numeric_columns = [
        "moisture_pct", "ph", "air_temp_c", "humidity_pct", "battery_v",
        "pump_sec",
    ]
    for column in numeric_columns:
        frame[column] = pd.to_numeric(frame[column], errors="coerce")
    frame = frame.dropna(subset=["timestamp"]).sort_values("timestamp")
    frame["pump_sec"] = frame["pump_sec"].fillna(0).clip(lower=0)
    frame["date"] = frame["timestamp"].dt.date
    return frame


def add_time_axis(axis):
    axis.xaxis.set_major_formatter(mdates.DateFormatter("%m-%d %H:%M"))
    axis.tick_params(axis="x", rotation=30)
    axis.grid(True, alpha=0.3)


def save_moisture_plot(frame, output_dir, dry, wet):
    figure, axis = plt.subplots(figsize=(11, 5))
    axis.plot(frame["timestamp"], frame["moisture_pct"], marker=".", label="Moisture")
    axis.axhline(dry, color="tab:red", linestyle="--", label=f"Dry ({dry:g}%)")
    axis.axhline(wet, color="tab:green", linestyle="--", label=f"Wet ({wet:g}%)")
    pump_events = frame[frame["pump_sec"] > 0]
    if not pump_events.empty:
        axis.scatter(pump_events["timestamp"], pump_events["moisture_pct"],
                     color="tab:blue", marker="^", s=70, label="Pump event")
    axis.set(title="Soil Moisture and Pump Events", ylabel="Moisture (%)")
    axis.legend()
    add_time_axis(axis)
    figure.tight_layout()
    figure.savefig(output_dir / "moisture.png", dpi=150)
    plt.close(figure)


def save_daily_water_plot(daily, output_dir):
    figure, axis = plt.subplots(figsize=(10, 5))
    axis.bar(daily["date"].astype(str), daily["water_ml"], color="tab:blue")
    axis.set(title="Daily Water Used", xlabel="Date", ylabel="Estimated water (mL)")
    axis.tick_params(axis="x", rotation=30)
    axis.grid(True, axis="y", alpha=0.3)
    figure.tight_layout()
    figure.savefig(output_dir / "daily_water_used.png", dpi=150)
    plt.close(figure)


def save_single_series(frame, output_dir, column, title, ylabel, filename):
    figure, axis = plt.subplots(figsize=(11, 5))
    axis.plot(frame["timestamp"], frame[column], marker=".", color="tab:purple")
    axis.set(title=title, ylabel=ylabel)
    add_time_axis(axis)
    figure.tight_layout()
    figure.savefig(output_dir / filename, dpi=150)
    plt.close(figure)


def save_climate_plot(frame, output_dir):
    figure, axis = plt.subplots(figsize=(11, 5))
    axis.plot(frame["timestamp"], frame["air_temp_c"], marker=".",
              color="tab:red", label="Temperature (°C)")
    axis.set_ylabel("Temperature (°C)", color="tab:red")
    axis.tick_params(axis="y", labelcolor="tab:red")
    humidity_axis = axis.twinx()
    humidity_axis.plot(frame["timestamp"], frame["humidity_pct"], marker=".",
                       color="tab:blue", label="Humidity (%)")
    humidity_axis.set_ylabel("Humidity (%)", color="tab:blue")
    humidity_axis.tick_params(axis="y", labelcolor="tab:blue")
    axis.set_title("Air Temperature and Humidity")
    add_time_axis(axis)
    figure.tight_layout()
    figure.savefig(output_dir / "temperature_humidity.png", dpi=150)
    plt.close(figure)


def make_daily_summary(frame, flow, output_dir):
    daily = frame.groupby("date", as_index=False).agg(
        pump_seconds=("pump_sec", "sum"),
        average_moisture_pct=("moisture_pct", "mean"),
        average_ph=("ph", "mean"),
        average_air_temp_c=("air_temp_c", "mean"),
        average_humidity_pct=("humidity_pct", "mean"),
        average_battery_v=("battery_v", "mean"),
    )
    daily["water_ml"] = daily["pump_seconds"] * flow
    daily.to_csv(output_dir / "daily_summary.csv", index=False, date_format="%Y-%m-%d")
    return daily


def main():
    args = parse_arguments()
    args.output_dir.mkdir(parents=True, exist_ok=True)
    frame = load_log(args.input)
    frame["water_ml"] = frame["pump_sec"] * args.flow
    daily = make_daily_summary(frame, args.flow, args.output_dir)

    save_moisture_plot(frame, args.output_dir, args.dry, args.wet)
    save_daily_water_plot(daily, args.output_dir)
    save_single_series(frame, args.output_dir, "ph", "Soil pH", "pH", "ph.png")
    save_climate_plot(frame, args.output_dir)
    save_single_series(frame, args.output_dir, "battery_v",
                       "Battery Voltage", "Voltage (V)", "battery_voltage.png")
    print(f"Saved graphs and daily_summary.csv in {args.output_dir}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, pd.errors.ParserError) as error:
        raise SystemExit(f"Error: {error}") from error
