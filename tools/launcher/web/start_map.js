// the map of a single run: drag a rocket to move it, drag the end of its arrow to turn it

import { Globe, RAD, GRAB, between } from "./globe.js";

const SHORTEST = 20, STRETCH = 1.7;  // px of an arrow at rest, and px per root of m/s on top
const STEEP = 89.9;                  // deg, seen from above a velocity straight up has no direction

const lengthOf = speed => SHORTEST + STRETCH * Math.sqrt(speed);

export class StartMap extends Globe {
  /** onChoose(index), onMove(index, changes to the start) while the user drags, onDrop() after it. */
  constructor({ onChoose, onMove, onDrop }) {
    super({});
    Object.assign(this, { onChoose, onMove, onDrop });
  }

  /** rockets: [{index, name, lat, lon, movable}], one that flies also has heading, speed and climb */
  show(rockets, chosen) {
    const own = rockets.find(r => r.index === chosen) ?? rockets[0];
    this.rockets = new Map(rockets.map(r => [r.index, r]));
    this.chosen = chosen;
    // a click on the Earth puts the chosen rocket there
    this.onCenter = own?.index === chosen && own.movable ? place => { this.onMove(chosen, place); this.onDrop(); } : null;
    super.show(own && { center: { lat: own.lat, lon: own.lon }, others: rockets.map(r => ({ index: r.index, name: r.name, place: [r.lat, r.lon, r.heading ?? null] })) });
  }

  /** All rockets in view, the whole Earth for a single place. */
  fit(half) {
    const all = [...this.rockets.values()], sum = [0, 0, 0];
    for (const { lat, lon } of all) [Math.cos(lat * RAD) * Math.cos(lon * RAD), Math.cos(lat * RAD) * Math.sin(lon * RAD), Math.sin(lat * RAD)].forEach((v, i) => { sum[i] += v; });
    const [x, y, z] = sum, middle = Math.hypot(x, y, z) > 1e-6 ? { lat: Math.atan2(z, Math.hypot(x, y)) / RAD, lon: Math.atan2(y, x) / RAD } : this.shown.center;
    const reach = Math.max(...all.map(r => between(middle, r).km));
    this.lookAt(middle, reach > 1e-3 ? reach : Infinity, half);
  }

  /** East and north at a place, as directions on the screen. */
  axesAt({ lat, lon }) {
    const a = lat * RAD, c = this.view.lat * RAD, l = (lon - this.view.lon) * RAD;
    return [[Math.cos(l), -Math.sin(c) * Math.sin(l)], [-Math.sin(a) * Math.sin(l), -Math.cos(c) * Math.cos(a) - Math.sin(c) * Math.sin(a) * Math.cos(l)]];
  }

  tipOf(other) {
    const rocket = this.rockets.get(other.index), { speed, climb } = rocket;
    if (speed === undefined) return super.tipOf(other);
    if (Math.abs(climb) > STEEP) return null;
    const [east, north] = this.axesAt(rocket), heading = rocket.heading * RAD, [x, y] = this.project(rocket.lat, rocket.lon);
    const way = [0, 1].map(i => Math.sin(heading) * east[i] + Math.cos(heading) * north[i]), k = lengthOf(speed) / Math.hypot(...way);
    return [x + way[0] * k, y + way[1] * k];
  }

  grab(at) {
    const away = ([x, y]) => Math.hypot(x - at[0], y - at[1]);
    const found = this.marks.flatMap(m => {
      const rocket = this.rockets.get(m.index), { seen } = m, behind = m.index !== this.chosen;
      return [{ rocket, seen, behind, at: [m.x, m.y] }, ...m.tip && rocket.movable && rocket.speed !== undefined ? [{ rocket, seen, behind, at: m.tip, from: [m.x, m.y] }] : []];
    }).filter(p => away(p.at) < GRAB).sort((a, b) => a.behind - b.behind || away(a.at) - away(b.at))[0];
    if (!found) return undefined;
    const { rocket, from } = found, { index } = rocket, off = [found.at[0] - at[0], found.at[1] - at[1]];
    const choose = () => { if (index !== this.chosen) this.onChoose(index); };
    if (!found.seen) return { cursor: "pointer", click: () => { choose(); this.moved = true; Object.assign(this.view, { lat: rocket.lat, lon: rocket.lon }); this.draw(); } };
    if (!rocket.movable) return { cursor: "pointer", click: choose };
    return {
      cursor: "move", click: choose, drop: this.onDrop,
      drag: ([x, y]) => {
        choose();
        const now = [x + off[0], y + off[1]];
        if (from) return this.turn(rocket, now[0] - from[0], now[1] - from[1]);
        const place = this.placeAt(...now);
        this.moved = true;
        if (place) this.onMove(index, this.round(place));
      },
    };
  }

  /** Points the arrow of a rocket at dx, dy from it. The speed stays, that is only typed in. */
  turn(rocket, dx, dy) {
    if (Math.hypot(dx, dy) < GRAB) return; // too close to tell a direction
    const [east, north] = this.axesAt(rocket);
    const heading = Math.round(Math.atan2(dx * north[1] - dy * north[0], dy * east[0] - dx * east[1]) / RAD + 180) % 360;
    this.onMove(rocket.index, { heading });
    this.readout.textContent = `${heading}°`;
  }

  drawShape(color) {
    this.drawOthers(color);
    const { g } = this;
    for (const { index, x, y, seen, tip } of this.marks) {
      const { speed } = this.rockets.get(index);
      g.save();
      g.fillStyle = color(`s${index % 8 + 1}`);
      if (tip && speed !== undefined) {
        g.save();
        g.translate(tip[0], tip[1]);
        g.rotate(Math.atan2(tip[1] - y, tip[0] - x));
        g.beginPath(); g.moveTo(4, 0); g.lineTo(-7, -5); g.lineTo(-7, 5); g.closePath(); g.fill();
        g.restore();
      }
      if (seen && index === this.chosen) {
        g.translate(x, y);
        g.beginPath(); g.moveTo(0, -6); g.lineTo(6, 0); g.lineTo(0, 6); g.lineTo(-6, 0); g.closePath(); g.fill();
      }
      g.restore();
    }
  }
}
