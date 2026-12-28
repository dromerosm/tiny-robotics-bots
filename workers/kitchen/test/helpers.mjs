import { readFileSync } from "node:fs";

export const fixture = (name) => readFileSync(new URL(`./fixtures/${name}`, import.meta.url), "utf8");

// The moment of the fixtures: 14:05 local time.
export const NOW = Date.parse("2026-12-28T13:05:00Z");
export const LAT = 40.4;
export const LON = -3.7;

const AROUND = "40.0,-4.0 41.0,-4.0 41.0,-3.0 40.0,-3.0 40.0,-4.0";
const AWAY = "42.0,-4.0 43.0,-4.0 43.0,-3.0 42.0,-3.0 42.0,-4.0";

function info(o, language, event, label) {
  const parameter = (name, value) =>
    `<parameter>\n<valueName>AEMET-Meteoalerta ${name}</valueName>\n<value>${value}</value>\n</parameter>`;
  return `<info>
    <language>${language}</language>
    <event>${event}</event>
    <eventCode>
      <valueName>AEMET-Meteoalerta fenomeno</valueName>
      <value>${o.code}</value>
    </eventCode>
    <onset>${o.onset}</onset>
    <expires>${o.expires}</expires>
    ${parameter("nivel", o.level)}
    ${label ? parameter("parametro", label) : ""}
    ${o.chance ? parameter("probabilidad", o.chance) : ""}
    <area>
      <areaDesc>Elsewhere</areaDesc>
      <polygon>${AWAY}</polygon>
    </area>
    <area>
      <areaDesc>Sampletown</areaDesc>
      <polygon>${o.outside ? AWAY : AROUND}</polygon>
    </area>
  </info>`;
}

// A CAP file as AEMET writes it: one info in Spanish, one in English.
export function cap(options = {}) {
  const o = {
    level: "amarillo",
    code: "VI;Vientos",
    onset: "2026-12-29T06:00:00+01:00",
    expires: "2026-12-29T17:59:59+01:00",
    event: "Moderate wind warning",
    detail: "VI;Maximum gust;80 km/h",
    chance: "40%-70%",
    languages: ["es-ES", "en-GB"],
    msgType: "Alert",
    ...options,
  };
  const infos = o.languages.map((l) =>
    l === "en-GB" ? info(o, l, o.event, o.detail) : info(o, l, "Aviso de nivel amarillo", o.detail && "VI;Racha máxima;80 km/h"),
  );
  return `<?xml version="1.0" encoding="UTF-8"?>
<alert xmlns = "urn:oasis:names:tc:emergency:cap:1.2">
  <msgType>${o.msgType}</msgType>
  ${infos.join("\n  ")}
</alert>
`;
}

// A GNU tar of these texts.
export function tar(texts) {
  const blocks = [];
  texts.forEach((text, i) => {
    const data = Buffer.from(text, "utf8");
    const header = Buffer.alloc(512);
    header.write(`Z_CAP_${i}.xml`, 0);
    header.write(data.length.toString(8).padStart(11, "0"), 124);
    header.write("0", 156);
    header.write("ustar  ", 257);
    blocks.push(header, data, Buffer.alloc((512 - (data.length % 512)) % 512));
  });
  blocks.push(Buffer.alloc(1024));
  return new Uint8Array(Buffer.concat(blocks));
}
