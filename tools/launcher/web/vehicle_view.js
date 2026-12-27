// draws a Vehicle from /api/check as a plain svg, nose up and to scale

import { number } from "./ui.js";

const VIEW = { width: 340, height: 440, pad: 14, centre: 128, halfWidth: 60 };
const THIN = 26; // px across, below this the stages are hard to tell apart
const LABEL_GAP = 14;

const svg = (tag, attributes = {}, ...children) => {
  const el = document.createElementNS("http://www.w3.org/2000/svg", tag);
  for (const [k, v] of Object.entries(attributes)) el.setAttribute(k, v);
  el.append(...children);
  return el;
};

/** Pixels per meter along the rocket and across it. length includes a nozzle that sticks out at the end. */
function scale(vehicle, stretch) {
  const points = vehicle.shapes.flatMap(s => s.points), widest = Math.max(0.01, ...points.map(p => Math.abs(p[1])));
  const length = Math.max(vehicle.length, ...points.map(p => p[0]));
  const along = Math.min((VIEW.height - 2 * VIEW.pad) / Math.max(length, 0.01), VIEW.halfWidth / widest);
  return { along, across: stretch ? Math.max(along, VIEW.halfWidth / 2 / widest) : along, widest, length };
}

/** True if the rocket is so slender that it needs stretching to be readable. */
export function isThin(vehicle) {
  const { across, widest } = scale(vehicle, false);
  return 2 * widest * across < THIN;
}

/** Largest 1, 2 or 5 times a power of ten that is at most a quarter of the length. */
function barLength(length) {
  const p = 10 ** Math.floor(Math.log10(length / 4));
  return p * [5, 2, 1].find(m => m * p <= length / 4);
}

/** Moves labels down until none overlap, then back up if they ran off the picture. */
function spread(ys) {
  const out = [...ys];
  for (let i = 1; i < out.length; i++) out[i] = Math.max(out[i], out[i - 1] + LABEL_GAP);
  let limit = VIEW.height - 6;
  for (let i = out.length - 1; i >= 0 && out[i] > limit; i--) { out[i] = limit; limit -= LABEL_GAP; }
  return out;
}

function symbol(kind, x, y) {
  if (kind === "gimbal") return svg("path", { class: "mark gimbal", d: `M${x} ${y}l-5 8h10z` });
  const circle = svg("circle", { class: `mark ${kind}`, cx: x, cy: y, r: 5 });
  return kind === "cm" ? svg("g", {}, circle, svg("path", { class: "mark cross", d: `M${x - 5} ${y}h10M${x} ${y - 5}v10` })) : circle;
}

/** The picture. options: {stage: index to highlight, stretch, action: what a click on a stage does, onStage(index)} */
export function drawVehicle(vehicle, { stage = null, stretch = false, action = "Edit", onStage } = {}) {
  const { along, across, widest, length } = scale(vehicle, stretch), { centre } = VIEW;
  const top = (VIEW.height - length * along) / 2;
  const px = ([x, y]) => `${(centre + y * across).toFixed(2)},${(top + x * along).toFixed(2)}`;
  const picture = svg("svg", { class: "vehicle", viewBox: `0 0 ${VIEW.width} ${VIEW.height}`, role: "group",
    "aria-label": `${vehicle.name}, ${number(vehicle.length)} m long` });

  // everything of a stage is one button, and the tag over it says what a click does
  const stages = new Map(), tag = svg("g", { class: "tag" }, svg("rect", { x: -20, y: -10, width: 40, height: 20, rx: 3 }), svg("text", { y: 4, "text-anchor": "middle" }, action));
  function stageGroup(i) {
    if (!stages.has(i)) {
      const el = svg("g", { class: `stage${i % 2 ? " odd" : ""}${i === stage ? " chosen" : ""}`, role: "button", tabindex: 0, "aria-label": `${action} stage ${i + 1}` });
      el.onclick = () => onStage?.(i);
      el.onkeydown = e => { if (e.key === "Enter" || e.key === " ") { e.preventDefault(); onStage?.(i); } };
      el.onpointerenter = el.onfocus = () => { tag.setAttribute("transform", `translate(${centre} ${middles.get(i) ?? 0})`); tag.classList.add("on"); };
      el.onpointerleave = el.onblur = () => tag.classList.remove("on");
      stages.set(i, el);
    }
    return stages.get(i);
  }
  const middles = new Map(vehicle.shapes.filter(s => s.part === "body").map(s => {
    const xs = s.points.map(p => p[0]);
    return [s.stage, top + (Math.min(...xs) + Math.max(...xs)) / 2 * along];
  }));

  for (const shape of vehicle.shapes) {
    const el = svg("polygon", { class: shape.part, points: shape.points.map(px).join(" ") });
    (Number.isInteger(shape.stage) && shape.part !== "nose" ? stageGroup(shape.stage) : picture).append(el);
  }

  const half = widest * across;
  for (const [i, y] of middles) stageGroup(i).append(svg("text", { x: centre - half - 10, y: y + 4, "text-anchor": "end" }, `Stage ${i + 1}`));
  picture.append(...stages.values());

  const marks = [...vehicle.marks].sort((a, b) => a.x - b.x), ys = marks.map(m => top + m.x * along);
  for (const [i, y] of spread(ys).entries()) {
    const right = centre + half + 10;
    picture.append(
      svg("path", { class: "leader", d: `M${centre + 6} ${ys[i]}L${right} ${ys[i]}L${right + 8} ${y}h4` }),
      symbol(marks[i].kind, centre, ys[i]),
      svg("text", { x: right + 15, y: y + 4 }, marks[i].label));
  }

  const bar = barLength(vehicle.length), bottom = VIEW.height - VIEW.pad;
  if (bar > 0) picture.append(
    svg("path", { class: "scale", d: `M4 ${bottom}h8M8 ${bottom}v${-bar * along}M4 ${bottom - bar * along}h8` }),
    svg("text", { x: 16, y: bottom - bar * along / 2 + 4 }, `${number(bar)} m`));
  picture.append(tag);
  return picture;
}
