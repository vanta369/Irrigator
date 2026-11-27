import { useCallback, useEffect, useMemo, useState } from "react";
import {
  Activity,
  AlertCircle,
  Battery,
  Check,
  ChevronDown,
  Clock3,
  Droplets,
  ExternalLink,
  Leaf,
  LoaderCircle,
  RefreshCw,
  Settings2,
  Thermometer,
  Wifi,
  X,
} from "lucide-react";
import {
  Area,
  AreaChart,
  CartesianGrid,
  Line,
  LineChart,
  ResponsiveContainer,
  Tooltip,
  XAxis,
  YAxis,
} from "recharts";

const STORAGE_KEY = "irrigator-dashboard-settings";
const REFRESH_INTERVAL_MS = 30_000;
const SENSOR_STALE_AFTER_MS = 30 * 60 * 1000;
const DRY_THRESHOLD_PCT = 35;
const WET_THRESHOLD_PCT = 60;
const MIN_PUMP_BATTERY_V = 11.2;

const EMPTY_SETTINGS = {
  dataSource: "thingspeak",
  channelId: "",
  readApiKey: "",
  deviceUrl: "",
};

function readSettings() {
  try {
    const saved = JSON.parse(localStorage.getItem(STORAGE_KEY) || "{}");
    return {
      dataSource: saved.dataSource === "local" ? "local" : "thingspeak",
      channelId: typeof saved.channelId === "string" ? saved.channelId : "",
      readApiKey: typeof saved.readApiKey === "string" ? saved.readApiKey : "",
      deviceUrl: typeof saved.deviceUrl === "string" ? saved.deviceUrl : "",
    };
  } catch {
    return EMPTY_SETTINGS;
  }
}

function parseField(value) {
  if (value == null || value === "") return null;
  const parsed = Number(value);
  return Number.isFinite(parsed) ? parsed : null;
}

function mapFeed(feed) {
  return {
    id: feed.entry_id,
    timestamp: feed.created_at,
    moisture: parseField(feed.field1),
    ph: parseField(feed.field2),
    temperature: parseField(feed.field3),
    humidity: parseField(feed.field4),
    battery: parseField(feed.field5),
    pumpSeconds: parseField(feed.field6),
  };
}

function formatNumber(value, digits = 1) {
  return value == null ? "—" : value.toFixed(digits);
}

function formatTime(value, options = {}) {
  if (!value) return "Waiting for first reading";
  const date = new Date(value);
  return Number.isNaN(date.getTime())
    ? "Unknown time"
    : date.toLocaleString(undefined, options);
}

function formatAge(value) {
  const timestamp = Date.parse(value || "");
  if (!Number.isFinite(timestamp)) return "Update time unavailable";
  const minutes = Math.max(0, Math.floor((Date.now() - timestamp) / 60_000));
  if (minutes < 1) return "Updated just now";
  if (minutes < 60) return `Updated ${minutes} min ago`;
  const hours = Math.floor(minutes / 60);
  return `Updated ${hours} hr${hours === 1 ? "" : "s"} ago`;
}

function getSystemStatus(latest, dataSource) {
  if (!latest) return null;

  const timestamp = Date.parse(latest.timestamp || "");
  if (!Number.isFinite(timestamp) || Date.now() - timestamp > SENSOR_STALE_AFTER_MS) {
    return {
      tone: "warning",
      title: "Sensor data may be stale",
      detail: `The latest ${dataSource === "local" ? "device" : "ThingSpeak"} sample is over 30 minutes old or has no valid timestamp.`,
    };
  }

  const hasSensorValues = [
    latest.moisture, latest.ph, latest.temperature, latest.humidity, latest.battery,
  ].some((value) => value != null);
  if (!hasSensorValues) {
    return {
      tone: "warning",
      title: "Sensor readings unavailable",
      detail: "The latest upload contains no valid sensor values. Check the probes and firmware logs.",
    };
  }
  if (latest.battery != null && latest.battery < MIN_PUMP_BATTERY_V) {
    return {
      tone: "alert",
      title: "Low battery — watering is inhibited",
      detail: `Battery is below the firmware's ${MIN_PUMP_BATTERY_V.toFixed(1)} V pump cutoff.`,
    };
  }
  if (latest.moisture != null && latest.moisture < DRY_THRESHOLD_PCT) {
    return {
      tone: "notice",
      title: "Soil is below the dry threshold",
      detail: "The controller may request watering; battery level, daily limits, and fault locks still apply.",
    };
  }
  if (latest.moisture != null && latest.moisture >= WET_THRESHOLD_PCT) {
    return {
      tone: "good",
      title: "Soil moisture target reached",
      detail: `Moisture is at or above the ${WET_THRESHOLD_PCT}% wet threshold.`,
    };
  }
  return {
    tone: "good",
    title: "System readings look normal",
    detail: "The latest sample is fresh and no watering threshold is currently indicated.",
  };
}

function MetricCard({ icon: Icon, label, value, unit, detail, tone = "mint" }) {
  return (
    <article className={`metric-card tone-${tone}`}>
      <div className="metric-top">
        <span className="metric-icon"><Icon size={18} strokeWidth={1.8} /></span>
        <span className="metric-label">{label}</span>
      </div>
      <div className="metric-value">
        {value}<span>{unit}</span>
      </div>
      <p className="metric-detail">{detail}</p>
    </article>
  );
}

function ChartTooltip({ active, payload, label, unit }) {
  if (!active || !payload?.length) return null;
  return (
    <div className="chart-tooltip">
      <strong>{label}</strong>
      {payload.map((item) => (
        <p key={item.dataKey} style={{ color: item.color }}>
          {item.name}: {formatNumber(item.value)}{unit}
        </p>
      ))}
    </div>
  );
}

function SettingsPanel({ settings, onSave, onClose }) {
  const [dataSource, setDataSource] = useState(settings.dataSource);
  const [channelId, setChannelId] = useState(settings.channelId);
  const [readApiKey, setReadApiKey] = useState(settings.readApiKey);
  const [deviceUrl, setDeviceUrl] = useState(settings.deviceUrl);

  function submit(event) {
    event.preventDefault();
    onSave({
      dataSource,
      channelId: channelId.trim(),
      readApiKey: readApiKey.trim(),
      deviceUrl: deviceUrl.trim().replace(/\/+$/, ""),
    });
  }

  return (
    <div className="modal-backdrop" onMouseDown={(event) => {
      if (event.target === event.currentTarget) onClose();
    }}>
      <section className="settings-panel" role="dialog" aria-modal="true" aria-labelledby="settings-title">
        <div className="settings-heading">
          <div>
            <span className="eyebrow">DATA SOURCE</span>
            <h2 id="settings-title">Connect your system</h2>
          </div>
          <button className="icon-button" onClick={onClose} aria-label="Close settings">
            <X size={19} />
          </button>
        </div>
        <p className="settings-copy">
          Choose cloud reporting through ThingSpeak or connect directly to the
          ESP32 on your Wi-Fi network.
        </p>
        <form onSubmit={submit}>
          <label htmlFor="data-source">Connection method</label>
          <select
            id="data-source"
            className="settings-select"
            value={dataSource}
            onChange={(event) => setDataSource(event.target.value)}
          >
            <option value="thingspeak">ThingSpeak cloud</option>
            <option value="local">Direct Wi-Fi (same network)</option>
          </select>
          {dataSource === "local" ? (
            <>
              <label htmlFor="device-url">ESP32 address</label>
              <input
                id="device-url"
                autoFocus
                type="url"
                pattern="https?://.+"
                title="Enter an HTTP or HTTPS address for the ESP32"
                required
                value={deviceUrl}
                onChange={(event) => setDeviceUrl(event.target.value)}
                placeholder="http://192.168.1.50"
              />
            </>
          ) : (
            <>
              <label htmlFor="channel-id">ThingSpeak channel ID</label>
              <input
                id="channel-id"
                autoFocus
                required
                inputMode="numeric"
                value={channelId}
                onChange={(event) => setChannelId(event.target.value)}
                placeholder="e.g. 1234567"
              />
              <label htmlFor="read-key">Read API key <span className="optional">(optional for public channels)</span></label>
              <input
                id="read-key"
                value={readApiKey}
                onChange={(event) => setReadApiKey(event.target.value)}
                placeholder="ThingSpeak read key"
                autoComplete="off"
              />
            </>
          )}
          <div className="settings-note">
            <AlertCircle size={16} />
            <span>{dataSource === "local"
              ? "Direct Wi-Fi requires the ESP32 and this browser to share a network. Use an HTTP dashboard address; HTTPS pages may block the device connection."
              : "The read key is saved in this browser only. Don’t use a write key here."}</span>
          </div>
          <div className="settings-actions">
            <button type="button" className="button button-secondary" onClick={onClose}>Cancel</button>
            <button type="submit" className="button button-primary"><Check size={16} /> Save & connect</button>
          </div>
        </form>
        {dataSource === "thingspeak" && (
          <a className="help-link" href="https://thingspeak.com/" target="_blank" rel="noreferrer">
            Open ThingSpeak <ExternalLink size={13} />
          </a>
        )}
      </section>
    </div>
  );
}

function App() {
  const [settings, setSettings] = useState(readSettings);
  const [feeds, setFeeds] = useState([]);
  const [channelName, setChannelName] = useState("");
  const [channelDescription, setChannelDescription] = useState("");
  const [status, setStatus] = useState("idle");
  const [error, setError] = useState("");
  const [lastUpdated, setLastUpdated] = useState(null);
  const [showSettings, setShowSettings] = useState(false);
  const [refreshIndex, setRefreshIndex] = useState(0);

  const refresh = useCallback(async (signal) => {
    const isLocal = settings.dataSource === "local";
    if (isLocal ? !settings.deviceUrl : !settings.channelId) {
      setFeeds([]);
      setStatus("unconfigured");
      return;
    }

    setStatus((current) => current === "ready" ? "refreshing" : "loading");
    setError("");
    const url = isLocal
      ? `${settings.deviceUrl}/api/feeds.json`
      : new URL(
        `https://api.thingspeak.com/channels/${encodeURIComponent(settings.channelId)}/feeds.json`,
      );
    if (!isLocal) {
      url.searchParams.set("results", "100");
      if (settings.readApiKey) url.searchParams.set("api_key", settings.readApiKey);
    }

    try {
      const response = await fetch(url, { signal });
      if (!response.ok) {
        throw new Error(isLocal
          ? `The ESP32 returned HTTP ${response.status}. Check its address and Wi-Fi connection.`
          : `ThingSpeak returned HTTP ${response.status}. Check the channel ID and read key.`);
      }
      const body = await response.json();
      if (!Array.isArray(body.feeds)) {
        throw new Error(body?.status || `${isLocal ? "The ESP32" : "ThingSpeak"} returned an unexpected response.`);
      }
      const nextFeeds = body.feeds.map(mapFeed);
      setFeeds(nextFeeds);
      setChannelName(body.channel?.name || "");
      setChannelDescription(body.channel?.description || "");
      setLastUpdated(new Date());
      setStatus("ready");
    } catch (requestError) {
      if (requestError.name === "AbortError") return;
      setError(requestError.message || `Could not reach ${isLocal ? "the ESP32" : "ThingSpeak"}.`);
      setStatus("error");
    }
  }, [settings]);

  useEffect(() => {
    const controller = new AbortController();
    refresh(controller.signal);
    const timer = window.setInterval(() => {
      refresh(controller.signal);
    }, REFRESH_INTERVAL_MS);
    return () => {
      controller.abort();
      window.clearInterval(timer);
    };
  }, [refresh, refreshIndex]);

  function saveSettings(nextSettings) {
    setSettings(nextSettings);
    try {
      localStorage.setItem(STORAGE_KEY, JSON.stringify(nextSettings));
    } catch {
      setError("Browser storage is unavailable. This connection will work until this tab is closed.");
    }
    setShowSettings(false);
    setRefreshIndex((index) => index + 1);
  }

  const latest = feeds.at(-1) || null;
  const chartData = useMemo(() => feeds.map((feed) => ({
    ...feed,
    time: feed.timestamp
      ? new Date(feed.timestamp).toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" })
      : "",
  })), [feeds]);
  const pumpSeconds = latest?.pumpSeconds ?? null;
  const recentPumpSeconds = feeds.reduce(
    (total, feed) => total + (feed.pumpSeconds || 0), 0,
  );
  const isConnected = status === "ready" || status === "refreshing";
  const systemStatus = getSystemStatus(latest, settings.dataSource);

  return (
    <main className="app-shell">
      <nav className="topbar">
        <a className="brand" href="/" aria-label="Irrigator dashboard">
          <span className="brand-mark"><Leaf size={19} /></span>
          <span>irrigator<span className="brand-dot">.</span></span>
        </a>
        <div className="topbar-right">
          <div className={`connection-pill ${isConnected ? "connected" : ""}`}>
            <span className="connection-dot" />
            {status === "loading" ? "Connecting" : isConnected ? `${settings.dataSource === "local" ? "ESP32" : "ThingSpeak"} connected` : status === "error" ? "Connection issue" : "Not connected"}
          </div>
          <button className="icon-button refresh-button" onClick={() => setRefreshIndex((index) => index + 1)} aria-label="Refresh readings">
            <RefreshCw size={17} className={status === "loading" || status === "refreshing" ? "spinning" : ""} />
          </button>
          <button className="button button-settings" onClick={() => setShowSettings(true)}>
            <Settings2 size={16} /><span>Data source</span><ChevronDown size={14} />
          </button>
        </div>
      </nav>

      <section className="hero">
        <div className="hero-copy">
          <div className="eyebrow"><span className="eyebrow-line" /> IRRIGATION SYSTEM OVERVIEW</div>
          <h1>Growing better,<br /><span>one reading at a time.</span></h1>
          <p>Field conditions and system activity, straight from your Irrigator.</p>
        </div>
        <div className="hero-aside">
          <div className="plant-orbit orbit-one" />
          <div className="plant-orbit orbit-two" />
          <div className="hero-plant"><Leaf size={72} strokeWidth={0.9} /></div>
          <span className="hero-aside-label">SMART GROWTH<br />STARTS HERE</span>
        </div>
      </section>

      {status === "unconfigured" && (
        <section className="notice-card">
          <div className="notice-icon"><Wifi size={20} /></div>
          <div>
            <strong>Connect a data source</strong>
            <p>Choose ThingSpeak or enter the Wi-Fi address of your ESP32.</p>
          </div>
          <button className="button button-primary" onClick={() => setShowSettings(true)}>Set up channel <ExternalLink size={15} /></button>
        </section>
      )}

      {status === "error" && (
        <section className="error-banner" role="alert">
          <AlertCircle size={18} />
          <div><strong>Couldn’t load readings</strong><p>{error}</p></div>
          <button className="button button-secondary" onClick={() => setRefreshIndex((index) => index + 1)}>Try again</button>
        </section>
      )}

      {status === "ready" && error && (
        <section className="error-banner storage-warning" role="status">
          <AlertCircle size={17} /><p>{error}</p>
          <button className="icon-button" onClick={() => setError("")} aria-label="Dismiss message"><X size={16} /></button>
        </section>
      )}

      <section className="section-heading">
        <div>
          <span className="eyebrow">LIVE CONDITIONS</span>
          <h2>{channelName || "Your growing environment"}</h2>
          {channelDescription && <p className="channel-description">{channelDescription}</p>}
        </div>
        <div className="updated-at">
          {status === "loading" || status === "refreshing"
            ? <><LoaderCircle size={14} className="spinning" /> Syncing readings</>
            : <><Clock3 size={14} /> Updated {formatTime(lastUpdated, { hour: "numeric", minute: "2-digit" })}</>}
        </div>
      </section>

      {systemStatus && (
        <section className={`system-status status-${systemStatus.tone}`} role="status">
          <span className="system-status-icon"><Activity size={18} /></span>
          <div className="system-status-copy">
            <strong>{systemStatus.title}</strong>
            <p>{systemStatus.detail}</p>
          </div>
          <span className="system-status-age"><Clock3 size={13} />{formatAge(latest.timestamp)}</span>
        </section>
      )}

      <section className="metrics-grid" aria-label="Latest sensor readings">
        <MetricCard icon={Droplets} label="Soil moisture" value={formatNumber(latest?.moisture)} unit="%" detail="Root-zone hydration" />
        <MetricCard icon={Activity} label="Soil pH" value={formatNumber(latest?.ph, 2)} unit="" detail="Acidity level" tone="violet" />
        <MetricCard icon={Thermometer} label="Air temperature" value={formatNumber(latest?.temperature)} unit="°C" detail="Ambient temperature" tone="amber" />
        <MetricCard icon={Droplets} label="Air humidity" value={formatNumber(latest?.humidity)} unit="%" detail="Relative humidity" tone="blue" />
        <MetricCard icon={Battery} label="Battery" value={formatNumber(latest?.battery, 2)} unit="V" detail="System voltage" tone="mint" />
        <MetricCard icon={Activity} label="Latest pump cycle" value={formatNumber(pumpSeconds, 0)} unit="s" detail={`${formatNumber(recentPumpSeconds, 0)} s across latest ${feeds.length} readings`} tone="amber" />
      </section>

      <section className="charts-grid">
        <article className="panel chart-panel moisture-panel">
          <div className="panel-heading">
            <div><span className="eyebrow">WATER BALANCE</span><h3>Soil moisture</h3></div>
            <span className="range-label"><span className="legend-dot mint-dot" /> Last {feeds.length || 100} readings</span>
          </div>
          {chartData.length ? (
            <ResponsiveContainer width="100%" height={248}>
              <AreaChart data={chartData} margin={{ top: 12, right: 8, left: -18, bottom: 0 }}>
                <defs><linearGradient id="moistureFill" x1="0" y1="0" x2="0" y2="1">
                  <stop offset="0%" stopColor="#92d7a7" stopOpacity={0.22} />
                  <stop offset="95%" stopColor="#92d7a7" stopOpacity={0} />
                </linearGradient></defs>
                <CartesianGrid stroke="#25342c" vertical={false} />
                <XAxis dataKey="time" tickLine={false} axisLine={false} tick={{ fill: "#829087", fontSize: 11 }} minTickGap={30} />
                <YAxis domain={[0, 100]} tickLine={false} axisLine={false} tick={{ fill: "#829087", fontSize: 11 }} tickFormatter={(value) => `${value}%`} />
                <Tooltip content={<ChartTooltip unit="%" />} />
                <Area type="monotone" dataKey="moisture" name="Moisture" stroke="#92d7a7" strokeWidth={2} fill="url(#moistureFill)" connectNulls />
              </AreaChart>
            </ResponsiveContainer>
          ) : <EmptyChart status={status} />}
          <div className="chart-footer"><span>DRY <b>0%</b></span><span>OPTIMAL RANGE <b>{DRY_THRESHOLD_PCT}–{WET_THRESHOLD_PCT}%</b></span><span>SATURATED <b>100%</b></span></div>
        </article>

        <article className="panel chart-panel climate-panel">
          <div className="panel-heading">
            <div><span className="eyebrow">GROWING CLIMATE</span><h3>Temperature & humidity</h3></div>
            <div className="chart-legend"><span><i className="legend-dot amber-dot" /> Temp</span><span><i className="legend-dot blue-dot" /> Humidity</span></div>
          </div>
          {chartData.length ? (
            <ResponsiveContainer width="100%" height={248}>
              <LineChart data={chartData} margin={{ top: 12, right: 8, left: -18, bottom: 0 }}>
                <CartesianGrid stroke="#25342c" vertical={false} />
                <XAxis dataKey="time" tickLine={false} axisLine={false} tick={{ fill: "#829087", fontSize: 11 }} minTickGap={30} />
                <YAxis yAxisId="left" tickLine={false} axisLine={false} tick={{ fill: "#829087", fontSize: 11 }} />
                <YAxis yAxisId="right" orientation="right" tickLine={false} axisLine={false} tick={{ fill: "#829087", fontSize: 11 }} />
                <Tooltip content={<ChartTooltip />} />
                <Line yAxisId="left" type="monotone" dataKey="temperature" name="Temperature" stroke="#e8b96f" strokeWidth={2} dot={false} connectNulls />
                <Line yAxisId="right" type="monotone" dataKey="humidity" name="Humidity" stroke="#82b3d5" strokeWidth={2} dot={false} connectNulls />
              </LineChart>
            </ResponsiveContainer>
          ) : <EmptyChart status={status} />}
          <div className="chart-footer"><span><i className="legend-dot amber-dot" /> Temperature °C</span><span><i className="legend-dot blue-dot" /> Relative humidity %</span></div>
        </article>

        <article className="panel chart-panel battery-panel">
          <div className="panel-heading">
            <div><span className="eyebrow">POWER</span><h3>Battery trend</h3></div>
            <span className="battery-current">{formatNumber(latest?.battery, 2)} <small>V</small></span>
          </div>
          {chartData.length ? (
            <ResponsiveContainer width="100%" height={206}>
              <AreaChart data={chartData} margin={{ top: 12, right: 8, left: -18, bottom: 0 }}>
                <defs><linearGradient id="batteryFill" x1="0" y1="0" x2="0" y2="1">
                  <stop offset="0%" stopColor="#82b3d5" stopOpacity={0.2} />
                  <stop offset="95%" stopColor="#82b3d5" stopOpacity={0} />
                </linearGradient></defs>
                <CartesianGrid stroke="#25342c" vertical={false} />
                <XAxis dataKey="time" tickLine={false} axisLine={false} tick={{ fill: "#829087", fontSize: 11 }} minTickGap={30} />
                <YAxis domain={["auto", "auto"]} tickLine={false} axisLine={false} tick={{ fill: "#829087", fontSize: 11 }} />
                <Tooltip content={<ChartTooltip unit=" V" />} />
                <Area type="monotone" dataKey="battery" name="Battery" stroke="#82b3d5" strokeWidth={2} fill="url(#batteryFill)" connectNulls />
              </AreaChart>
            </ResponsiveContainer>
          ) : <EmptyChart status={status} />}
        </article>

        <article className="panel pump-panel">
          <div className="panel-heading">
            <div><span className="eyebrow">WATERING ACTIVITY</span><h3>Pump cycles</h3></div>
            <span className="pump-icon"><Droplets size={18} /></span>
          </div>
          <div className="pump-total">{formatNumber(recentPumpSeconds, 0)}<span>sec</span></div>
          <p className="pump-description">Pump runtime recorded in the latest {feeds.length} {settings.dataSource === "local" ? "device reading" : "ThingSpeak entries"}.</p>
          <div className="pump-latest">
            <span>Most recent cycle</span>
            <strong>{pumpSeconds == null ? "—" : `${formatNumber(pumpSeconds, 0)} sec`}</strong>
          </div>
          <p className="pump-footnote">{settings.dataSource === "local" ? "Direct Wi-Fi displays the latest reading from the ESP32." : "ThingSpeak stores the last 100 readings for this view."}</p>
        </article>
      </section>

      <section className="panel readings-panel">
        <div className="panel-heading readings-heading">
          <div><span className="eyebrow">HISTORY</span><h3>Recent readings</h3></div>
          <span className="entries-count">{feeds.length} ENTRIES</span>
        </div>
        <div className="table-scroll">
          <table>
            <thead><tr><th>TIME</th><th>MOISTURE</th><th>SOIL PH</th><th>TEMP</th><th>HUMIDITY</th><th>BATTERY</th><th>PUMP</th></tr></thead>
            <tbody>
              {[...feeds].reverse().slice(0, 8).map((feed) => (
                <tr key={feed.id ?? feed.timestamp}>
                  <td>{formatTime(feed.timestamp, { month: "short", day: "numeric", hour: "numeric", minute: "2-digit" })}</td>
                  <td><span className="table-moisture">{formatNumber(feed.moisture)}%</span></td>
                  <td>{formatNumber(feed.ph, 2)}</td>
                  <td>{formatNumber(feed.temperature)}°C</td>
                  <td>{formatNumber(feed.humidity)}%</td>
                  <td>{formatNumber(feed.battery, 2)}V</td>
                  <td>{feed.pumpSeconds == null ? "—" : `${formatNumber(feed.pumpSeconds, 0)}s`}</td>
                </tr>
              ))}
              {!feeds.length && (
                <tr><td className="table-empty" colSpan="7">
                  {status === "loading" ? "Connecting to data source…" : "No readings yet. Configure a data source to get started."}
                </td></tr>
              )}
            </tbody>
          </table>
        </div>
      </section>

      <footer className="footer">
        <span><span className="footer-mark"><Leaf size={14} /></span> IRRIGATOR MONITORING</span>
        <span>Sensor updates every 30 seconds <span className="footer-divider">·</span> Data via {settings.dataSource === "local" ? "direct Wi-Fi" : "ThingSpeak"}</span>
      </footer>
      {showSettings && <SettingsPanel settings={settings} onSave={saveSettings} onClose={() => setShowSettings(false)} />}
    </main>
  );
}

function EmptyChart({ status }) {
  return (
    <div className="empty-chart">
      {status === "loading" ? <LoaderCircle size={20} className="spinning" /> : <Activity size={20} />}
      <span>{status === "loading" ? "Loading sensor data" : "Chart will appear when readings arrive"}</span>
    </div>
  );
}

export default App;
