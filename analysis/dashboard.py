#!/usr/bin/env python3
"""Local web dashboard for Irrigator log.csv files."""

import argparse
import csv
import json
import mimetypes
from datetime import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse


REQUIRED_COLUMNS = {
    "timestamp",
    "group",
    "moisture_pct",
    "moisture_mv",
    "ph",
    "ph_mv",
    "air_temp_c",
    "humidity_pct",
    "battery_v",
    "pump_sec",
    "note",
}

NUMBER_COLUMNS = (
    "moisture_pct",
    "moisture_mv",
    "ph",
    "ph_mv",
    "air_temp_c",
    "humidity_pct",
    "battery_v",
    "pump_sec",
)


def number(value):
    try:
        return float(value)
    except (TypeError, ValueError):
        return None


def load_log(path):
    if not path.is_file():
        raise FileNotFoundError(f"Log file does not exist: {path}")

    with path.open("r", newline="", encoding="utf-8-sig") as source:
        reader = csv.DictReader(source)
        missing = REQUIRED_COLUMNS.difference(reader.fieldnames or [])
        if missing:
            raise ValueError(
                f"CSV is missing required columns: {', '.join(sorted(missing))}"
            )

        rows = []
        for index, row in enumerate(reader):
            timestamp = (row.get("timestamp") or "").strip()
            if timestamp:
                try:
                    datetime.strptime(timestamp, "%Y-%m-%d %H:%M:%S")
                except ValueError:
                    timestamp = ""
            parsed = {
                "row": index + 1,
                "timestamp": timestamp,
                "group": (row.get("group") or "").strip(),
                "note": (row.get("note") or "").strip(),
            }
            for column in NUMBER_COLUMNS:
                parsed[column] = number(row.get(column))
            rows.append(parsed)

    rows.sort(key=lambda row: row["timestamp"] or "")
    return [row for row in rows if row["timestamp"]]


def mean(rows, column):
    values = [row[column] for row in rows if row[column] is not None]
    return round(sum(values) / len(values), 2) if values else None


def summarize(rows):
    if not rows:
        return {
            "cycles": 0,
            "pump_seconds": 0,
            "average_moisture_pct": None,
            "average_ph": None,
            "average_air_temp_c": None,
            "average_humidity_pct": None,
            "average_battery_v": None,
            "latest_timestamp": None,
            "latest_status": "No data",
        }

    latest = rows[-1]
    note = latest["note"].upper()
    if "FAULT_LOCK" in note:
        status = "Fault lock"
    elif "LOW_BATT" in note:
        status = "Low battery"
    elif "DAILY_CAP" in note:
        status = "Daily pump limit"
    elif "WATERED" in note:
        status = "Recently watered"
    else:
        status = "Normal"

    pump_seconds = sum(
        row["pump_sec"] or 0 for row in rows if row["pump_sec"] is not None
    )
    return {
        "cycles": len(rows),
        "pump_seconds": round(pump_seconds, 1),
        "average_moisture_pct": mean(rows, "moisture_pct"),
        "average_ph": mean(rows, "ph"),
        "average_air_temp_c": mean(rows, "air_temp_c"),
        "average_humidity_pct": mean(rows, "humidity_pct"),
        "average_battery_v": mean(rows, "battery_v"),
        "latest_timestamp": latest["timestamp"],
        "latest_status": status,
    }


DASHBOARD_HTML = r"""<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>Irrigator Analysis</title>
  <style>
    :root { color-scheme: dark; --bg:#0b1512; --panel:#13251f; --line:#29483d;
      --green:#71d9a4; --muted:#a9bbb4; --blue:#76b9ff; --yellow:#ffd166; }
    * { box-sizing:border-box; }
    body { margin:0; font-family:system-ui,-apple-system,sans-serif;
      background:linear-gradient(135deg,#09130f,#102219); color:#edf7f2; }
    main { max-width:1200px; margin:auto; padding:24px; }
    header { display:flex; justify-content:space-between; align-items:end;
      gap:16px; margin-bottom:20px; }
    h1 { margin:0; } h2 { margin-top:0; font-size:18px; }
    #updated { color:var(--muted); font-size:13px; }
    .cards { display:grid; grid-template-columns:repeat(6,minmax(120px,1fr)); gap:12px; }
    .card,.panel { background:var(--panel); border:1px solid var(--line);
      border-radius:12px; box-shadow:0 8px 30px #0003; }
    .card { padding:14px; } .card label { display:block; color:var(--muted);
      font-size:12px; margin-bottom:5px; } .card strong { font-size:22px; }
    .grid { display:grid; grid-template-columns:repeat(2,minmax(0,1fr)); gap:12px;
      margin-top:12px; }
    .panel { padding:16px; min-height:260px; }
    canvas { width:100%; height:220px; }
    table { width:100%; border-collapse:collapse; font-size:13px; }
    th,td { text-align:left; padding:8px; border-bottom:1px solid var(--line); }
    th { color:var(--muted); }
    .wide { grid-column:1/-1; } .table-wrap { max-height:360px; overflow:auto; }
    .status { color:var(--green); } .error { color:#ff8c8c; }
    @media (max-width:900px) {
      .cards { grid-template-columns:repeat(3,1fr); }
      .grid { grid-template-columns:1fr; } .wide { grid-column:auto; }
    }
  </style>
</head>
<body>
<main>
  <header>
    <div><h1>Irrigator Analysis</h1><span id="status">Loading…</span></div>
    <div id="updated"></div>
  </header>
  <section class="cards" id="cards"></section>
  <section class="grid">
    <div class="panel"><h2>Moisture and Pump Events</h2><canvas id="moistureChart"></canvas></div>
    <div class="panel"><h2>Climate</h2><canvas id="climateChart"></canvas></div>
    <div class="panel"><h2>Soil pH</h2><canvas id="phChart"></canvas></div>
    <div class="panel"><h2>Battery</h2><canvas id="batteryChart"></canvas></div>
    <div class="panel wide"><h2>Recent Cycles</h2><div class="table-wrap">
      <table><thead><tr><th>Time</th><th>Moisture</th><th>pH</th>
      <th>Temperature</th><th>Humidity</th><th>Battery</th><th>Pump s</th><th>Notes</th></tr></thead>
      <tbody id="rows"></tbody></table>
    </div></div>
  </section>
</main>
<script>
const value = (v, digits=1) => v == null ? "—" : v.toFixed(digits);
let data = [];

async function refresh() {
  try {
    const [summaryResponse, dataResponse] = await Promise.all([
      fetch("/api/summary"), fetch("/api/data")
    ]);
    if (!summaryResponse.ok || !dataResponse.ok) throw new Error("API request failed");
    const summary = await summaryResponse.json();
    data = (await dataResponse.json()).rows;
    document.getElementById("status").textContent = summary.latest_status;
    document.getElementById("status").className =
      summary.latest_status.includes("Fault") || summary.latest_status.includes("Low")
        ? "error" : "status";
    document.getElementById("updated").textContent =
      "Latest cycle: " + (summary.latest_timestamp || "none");

    const cards = [
      ["Cycles", summary.cycles],
      ["Pump seconds", summary.pump_seconds],
      ["Moisture avg", value(summary.average_moisture_pct) + "%"],
      ["pH avg", value(summary.average_ph, 2)],
      ["Temperature avg", value(summary.average_air_temp_c) + " °C"],
      ["Battery avg", value(summary.average_battery_v, 2) + " V"]
    ];
    document.getElementById("cards").innerHTML = cards.map(([label, v]) =>
      `<div class="card"><label>${label}</label><strong>${v}</strong></div>`).join("");

    drawLine("moistureChart", [
      {name:"Moisture", key:"moisture_pct", color:"#71d9a4"},
      {name:"Dry", fixed:35, color:"#ff8c8c"},
      {name:"Wet", fixed:60, color:"#76b9ff"}
    ], "%");
    drawLine("climateChart", [
      {name:"Temperature", key:"air_temp_c", color:"#ffd166"},
      {name:"Humidity", key:"humidity_pct", color:"#76b9ff"}
    ], "");
    drawLine("phChart", [{name:"pH", key:"ph", color:"#b49cff"}], "");
    drawLine("batteryChart", [{name:"Battery", key:"battery_v", color:"#71d9a4"}], " V");

    document.getElementById("rows").innerHTML = data.slice(-30).reverse().map(row =>
      `<tr><td>${row.timestamp || "—"}</td><td>${value(row.moisture_pct)}%</td>
      <td>${value(row.ph,2)}</td><td>${value(row.air_temp_c)} °C</td>
      <td>${value(row.humidity_pct)}%</td><td>${value(row.battery_v,2)} V</td>
      <td>${value(row.pump_sec,0)}</td><td>${row.note || "—"}</td></tr>`).join("");
  } catch (error) {
    document.getElementById("status").textContent = "Could not load log: " + error.message;
    document.getElementById("status").className = "error";
  }
}

function drawLine(canvasId, series, suffix) {
  const canvas = document.getElementById(canvasId);
  const rect = canvas.getBoundingClientRect();
  const dpr = window.devicePixelRatio || 1;
  canvas.width = rect.width * dpr; canvas.height = rect.height * dpr;
  const ctx = canvas.getContext("2d");
  ctx.scale(dpr,dpr);
  const w=rect.width,h=rect.height,p={l:48,r:12,t:10,b:32};
  ctx.clearRect(0,0,w,h);
  ctx.strokeStyle="#29483d"; ctx.fillStyle="#a9bbb4"; ctx.font="11px system-ui";
  const present = series.flatMap(s => s.fixed == null
    ? data.map(r => r[s.key]).filter(v => v != null) : [s.fixed]);
  let min = present.length ? Math.min(...present) : 0;
  let max = present.length ? Math.max(...present) : 1;
  if (min===max) max=min+1;
  const pad=(max-min)*0.08; min-=pad; max+=pad;
  for(let i=0;i<=4;i++){
    const y=p.t+(h-p.t-p.b)*i/4;
    ctx.beginPath();ctx.moveTo(p.l,y);ctx.lineTo(w-p.r,y);ctx.stroke();
    const label=max-(max-min)*i/4;
    ctx.fillText(label.toFixed(label<10?1:0)+suffix,p.l-43,y+4);
  }
  const xAt=i => p.l+(data.length<=1?0:(w-p.l-p.r)*i/(data.length-1));
  const yAt=v => p.t+(h-p.t-p.b)*(1-(v-min)/(max-min));
  series.forEach(s=>{
    ctx.strokeStyle=s.color;ctx.lineWidth=2;ctx.beginPath();
    let started=false;
    data.forEach((row,i)=>{
      const v=s.fixed != null?s.fixed:row[s.key];
      if(v==null)return;
      const x=xAt(i),y=yAt(v);
      if(!started){ctx.moveTo(x,y);started=true;}else ctx.lineTo(x,y);
    });
    ctx.stroke();
  });
  if(data.length){
    ctx.fillStyle="#a9bbb4";
    ctx.fillText(data[0].timestamp.slice(5,16),p.l,h-8);
    ctx.textAlign="right";ctx.fillText(data[data.length-1].timestamp.slice(5,16),w-p.r,h-8);
    ctx.textAlign="left";
  }
}
window.addEventListener("resize",refresh);
refresh();
setInterval(refresh,30000);
</script>
</body>
</html>
"""


class DashboardHandler(BaseHTTPRequestHandler):
    log_path = Path("log.csv")
    pump_flow_ml_s = 25.0

    def send_json(self, payload, status=200):
        body = json.dumps(payload).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        request = urlparse(self.path)
        if request.path == "/" or request.path == "/index.html":
            body = DASHBOARD_HTML.encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return

        try:
            rows = load_log(self.log_path)
            if request.path == "/api/data":
                limit = parse_qs(request.query).get("limit", [""])[0]
                if limit.isdigit():
                    rows = rows[-int(limit):]
                self.send_json({"rows": rows})
                return
            if request.path == "/api/summary":
                summary = summarize(rows)
                summary["estimated_water_ml"] = round(
                    summary["pump_seconds"] * self.pump_flow_ml_s, 1
                )
                summary["log_path"] = str(self.log_path)
                self.send_json(summary)
                return
        except (OSError, ValueError) as error:
            self.send_json({"error": str(error)}, status=404)
            return

        self.send_json({"error": "Not found"}, status=404)

    def log_message(self, format, *args):
        return


def parse_arguments():
    parser = argparse.ArgumentParser(
        description="Serve a local irrigation analysis dashboard."
    )
    parser.add_argument("--input", type=Path, default=Path("log.csv"),
                        help="CSV file created by the main firmware")
    parser.add_argument("--host", default="127.0.0.1",
                        help="Listen address (default: 127.0.0.1)")
    parser.add_argument("--port", type=int, default=8000,
                        help="Listen port (default: 8000)")
    parser.add_argument("--flow", type=float, default=25.0,
                        help="Measured pump flow in mL/s")
    args = parser.parse_args()
    if args.flow < 0:
        parser.error("--flow must be zero or greater")
    return args


def main():
    args = parse_arguments()
    log_path = args.input.resolve()
    DashboardHandler.log_path = log_path
    DashboardHandler.pump_flow_ml_s = args.flow
    server = ThreadingHTTPServer((args.host, args.port), DashboardHandler)
    print(f"Irrigator dashboard: http://{args.host}:{args.port}")
    print(f"Reading: {log_path}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
