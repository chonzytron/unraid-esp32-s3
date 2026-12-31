// Stands in for an Unraid server: answers GraphQL queries from made-up data, checked against
// Unraid's own published schema, so a query that a real server would refuse is refused here too.
// usage: node mock_unraid.mjs SCHEMA.graphql SCENE PORT [PERMISSIONS]
//   SCENE: healthy problem check rebuild stopped big      PERMISSIONS: ARRAY,INFO,DOCKER,...
import { createServer } from "node:http";
import { readFileSync } from "node:fs";
import { buildSchema, graphql, GraphQLError, GraphQLScalarType } from "graphql";

const [, , schemaPath, scene, port, permArg = "ARRAY,INFO,DOCKER,NOTIFICATIONS"] = process.argv;
const perms = new Set(permArg.split(","));
const schema = buildSchema(readFileSync(schemaPath, "utf8"), { assumeValid: true });
const DENIED = { upsDevices: "CONFIG", array: "ARRAY", parityHistory: "ARRAY", metrics: "INFO", info: "INFO", docker: "DOCKER", notifications: "NOTIFICATIONS" };
const oldUps = !("network" in schema.getType("Metrics").getFields()); // early versions ask for no permission here
const TB = 976562500, HOUR = 3600e3;
let calls = 0;

const disk = (name, type, size, temp, id, used, more = {}) => ({
  id: `4f2a9c:${id}_S0ME1D`, idx: 1, name, type, size: size * TB, temp, status: "DISK_OK", rotational: true, numErrors: 0,
  color: temp === null ? "GREEN_BLINK" : "GREEN_ON", isSpinning: temp !== null,
  fsSize: used === undefined ? null : size * TB, fsUsed: used === undefined ? null : used * TB, fsFree: used === undefined ? null : (size - used) * TB, ...more });

const bad = scene === "problem";
const p2 = bad ? { status: "DISK_DSBL", color: "RED_ON" } : {};
let disks = [
  disk("disk1", "DATA", 8, 35, "ST8000VN004-3CP101", 6.1), disk("disk2", "DATA", 8, bad ? 47 : 37, "TOSHIBA_HDWG480", 7.2),
  disk("disk3", "DATA", 4, null, "WDC_WD40EFRX-68N32N0", 2.9), disk("disk4", "DATA", 4, null, "WDC_WD40EFRX-68N32N0", 0.8)];
if (scene === "rebuild") Object.assign(disks[1], { status: "DISK_INVALID", color: "YELLOW_ON" });
if (scene === "big") disks = Array.from({ length: 21 }, (_, i) => disk(`disk${i + 1}`, "DATA", 8, i % 4 ? 30 + (i % 9) : null, "ST8000VN004-3CP101", ((i * 37) % 100) * 0.08));
const running = scene === "check" || scene === "rebuild";

const sum = (k) => String(disks.reduce((a, d) => a + (d[k] ?? 0), 0));
const array = () => ({
  id: "array", state: scene === "stopped" ? "STOPPED" : "STARTED",
  capacity: { kilobytes: { free: sum("fsFree"), used: sum("fsUsed"), total: sum("fsSize") } },
  parities: [disk("parity", "PARITY", 8, 36, "ST8000VN004-3CP101"), disk("parity2", "PARITY", 8, 39, "ST8000DM004-2CX188", undefined, p2)],
  disks,
  caches: [disk("cache", "CACHE", 1, 41, "Samsung_SSD_980_1TB", 0.46, { rotational: false }), ...(scene === "big" ? [disk("cache2", "CACHE", 1, 40, "Samsung_SSD_980_1TB", undefined, { rotational: false })] : [])],
  parityCheckStatus: running ? { status: "RUNNING", progress: 42, speed: "155", date: new Date(Date.now() - 6 * HOUR), duration: 21600 }
    : { status: "COMPLETED", progress: 0, speed: "0", date: new Date(Date.now() - 250 * HOUR), duration: 50000 } });

let names = ("photos photos-db music cameras movies shows books notes passwords files downloads home dns proxy database metrics " +
  "wiki mail backup speedtest git recipes printer chat weather notes-db").split(" ");
if (scene === "big") names = names.concat(names.map((n) => n + "-2"));
const containers = names.map((n) => ({ names: ["/" + n], state: "RUNNING", status: "Up 6 days" + (n === "photos" ? " (healthy)" : "") }));
containers.push({ names: ["/old-wiki"], state: "EXITED", status: "Exited (0) 2 weeks ago" }, { names: ["/old-test"], state: "EXITED", status: "Exited (1) 3 weeks ago" });
if (bad) {
  Object.assign(containers[10], { state: "EXITED", status: "Exited (1) 2 hours ago" });
  containers[3].status = "Up 6 days (unhealthy)";
}
for (const c of containers) {
  const url = /-db$|-2$|^old/.test(c.names[0]) ? null : `${process.env.ICONS || "https://icons.invalid"}${c.names[0]}.png`;
  Object.assign(c, { iconUrl: url, labels: { "org.opencontainers.image.title": c.names[0], ...(url ? { "net.unraid.docker.icon": url } : {}) } });
}

const note = (importance, hours, title, subject, description) => ({ importance, title, subject, description, timestamp: new Date(Date.now() - hours * HOUR).toISOString() });
const notes = [note("INFO", 2, "Plugin update", "Notice [TOWER] - Version update 2026.12.28", "A new version of Community Applications is available")];
if (bad) notes.push(
  note("ALERT", 1.5, "Unraid Parity 2 disk error", "Alert [TOWER] - Parity 2 in error state (disk dsbl)", "ST8000DM004-2CX188 (sdx)"),
  note("WARNING", 1, "Unraid Parity 2 SMART health [197]", "Warning [TOWER] - current pending sector is 24", "ST8000DM004-2CX188 (sdx)"),
  note("WARNING", 1, "Unraid Disk 2 temperature", "Warning [TOWER] - Disk 2 is hot (47&#8201;&#176;C)", "TOSHIBA_HDWG480 (sdx)<br>Check the <b>fans</b>"));

const wave = (a, b, c) => { const i = calls % 400; return (0.25 + ((i * 7) % 5) / 25 + (i % 110 > 40 && i % 110 < 58 ? a : 0) + (i % 110 > 78 ? b : 0)) * c; };
const nic = (name, k = 1) => ({ name, operstate: "up", rxSec: 1.05e7 * wave(1.6, 0.5, 1) * k, txSec: 1.5e6 * wave(0.2, 1.1, 1) * k });
const root = {
  array, parityHistory: () => [{ date: new Date(Date.now() - 250 * HOUR), duration: 50000, status: "COMPLETED", errors: 0, speed: "155" }],
  metrics: () => (calls++, { cpu: { percentTotal: 20 + 60 * wave(0.7, 0.1, 0.5) }, memory: { total: 33500000000, available: 13000000000 },
    network: [nic("lo", 9), nic("eth0"), nic("br0"), nic("docker0", 0.3), nic("veth12ab", 0.3)] }),
  info: { time: new Date(), os: { hostname: "Tower", uptime: new Date(Date.now() - 18.2 * 24 * HOUR).toISOString() },
    versions: { core: { unraid: "7.2.3", api: "4.x" } }, display: { hot: 45, max: 55 }, cpu: { packages: { temp: [51.6] } } },
  docker: () => { if (scene === "stopped") throw new Error("connect ENOENT /var/run/docker.sock"); return { containers: () => containers }; },
  notifications: { overview: { unread: { info: 1, warning: bad ? 2 : 0, alert: bad ? 1 : 0, total: notes.length } }, list: () => notes },
  upsDevices: () => { if (scene !== "big") { if (oldUps) throw new Error("Failed to get UPS data"); return []; } return [{ status: "ONLINE", battery: { chargeLevel: 100 } }]; } };

for (const [f, need] of Object.entries(DENIED)) {
  if (perms.has(need) || (f === "upsDevices" && oldUps)) continue;
  root[f] = () => { throw new GraphQLError("Forbidden resource", { extensions: { code: "FORBIDDEN" } }); };
}

createServer((req, res) => {
  let body = "";
  req.on("data", (d) => (body += d)).on("end", async () => {
    const send = (code, o) => { res.writeHead(code, { "content-type": "application/json" }); res.end(JSON.stringify(o)); };
    if (req.url !== "/graphql" || req.method !== "POST") return send(404, {});
    if (req.headers["x-api-key"] !== "test-key") return send(200, { errors: [{ message: "API key validation failed", extensions: { code: "UNAUTHENTICATED" } }], data: null });
    const source = JSON.parse(body).query;
    if (process.env.SHOW) console.log(source);
    const out = await graphql({ schema, source, rootValue: root });
    if (out.errors && process.env.SHOW) console.log("  ->", out.errors[0].message);
    send(out.data === undefined ? 400 : 200, out);
  });
}).listen(Number(port), "127.0.0.1", () => console.log("ready"));
