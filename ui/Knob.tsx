import { useRef } from "react";

// The knob of Dark Growl and Dark Pride: a 3D chrome skirt and cap, a lit 0-10 scale, a glass lens. Drag up/down
// (Shift: fine), mouse wheel, arrow keys, double-click to reset. The look is in hardware.css (.knob...).
// KnobFace draws it from a normalised value; ValueKnob drives it with a plain value (each app adds its own
// wrappers, e.g. Dark Growl's plugin-parameter knobs).

const START = -135; // degrees, 0 = straight up
const SWEEP = 270;
const DRAG_PIXELS = 220; // vertical pixels for the full range (hold Shift for fine control)

function polar(cx: number, cy: number, r: number, deg: number) {
  const rad = ((deg - 90) * Math.PI) / 180;
  return { x: cx + r * Math.cos(rad), y: cy + r * Math.sin(rad) };
}

function arc(cx: number, cy: number, r: number, from: number, to: number) {
  if (Math.abs(to - from) < 0.01) return "";
  const [a, b] = from < to ? [from, to] : [to, from];
  const s = polar(cx, cy, r, a);
  const e = polar(cx, cy, r, b);
  const large = b - a > 180 ? 1 : 0;
  return `M ${s.x} ${s.y} A ${r} ${r} 0 ${large} 1 ${e.x} ${e.y}`;
}

export interface KnobFaceProps {
  label: string;
  normalised: number;
  valueText: string;
  zero?: number;       // where the value arc starts (0-1); bipolar knobs start in the middle
  size: number;
  disabled: boolean;
  keyStep: number;     // normalised amount per arrow key press
  fineKeys: boolean;   // Shift + arrow moves a fifth as far (off for stepped knobs, where it would snap back)
  aria: { min: number; max: number; now: number };
  set(n: number): void;
  begin(): void;
  end(): void;
  reset(): void;
}

// The drawing and the mouse/keyboard handling, shared by every kind of knob.
export function KnobFace({ label, normalised, valueText, zero = 0, size, disabled, keyStep, fineKeys, aria, set, begin, end, reset }: KnobFaceProps) {
  const drag = useRef<{ y: number; start: number } | null>(null);

  const angle = START + SWEEP * normalised;
  const g = knobGeometry(size);
  const c = size / 2;
  const capY = c - g.capRise;
  const topY = c - g.topRise;

  // The 0-10 scale printed round the knob (with half steps): the ticks between the knob's zero
  // and its value are lit. A tiny tolerance keeps the tick under the pointer lit.
  const lo = Math.min(zero, normalised) - 1e-4;
  const hi = Math.max(zero, normalised) + 1e-4;
  let lit = "";
  let unlit = "";
  for (let i = 0; i <= 20; i++) {
    const t = i / 20;
    const a = START + SWEEP * t;
    const p = polar(c, c, i % 2 === 0 ? g.tickMajor : g.tickMinor, a);
    const q = polar(c, c, g.tickOuter, a);
    const seg = `M ${p.x.toFixed(2)} ${p.y.toFixed(2)} L ${q.x.toFixed(2)} ${q.y.toFixed(2)} `;
    if (t >= lo && t <= hi) lit += seg; else unlit += seg;
  }

  const valueArc = arc(c, c, g.pipe, START + SWEEP * zero, angle);
  const grooveFrom = polar(c, capY, g.cap * 0.2, angle);
  const grooveTo = polar(c, capY, g.cap * 0.86, angle);
  const lens = polar(c, topY, g.cap + (g.skirt - g.cap) * 0.5, angle);
  const onPointerDown = (e: React.PointerEvent) => {
    if (disabled) return;
    e.currentTarget.setPointerCapture(e.pointerId);
    drag.current = { y: e.clientY, start: normalised };
    begin();
  };

  const onPointerMove = (e: React.PointerEvent) => {
    if (!drag.current) return;
    const scale = e.shiftKey ? 0.2 : 1;
    const delta = ((drag.current.y - e.clientY) / DRAG_PIXELS) * scale;
    set(drag.current.start + delta);
  };

  const onPointerUp = () => {
    if (!drag.current) return;
    drag.current = null;
    end();
  };

  const nudge = (amount: number) => {
    begin();
    set(normalised + amount);
    end();
  };

  const onKeyDown = (e: React.KeyboardEvent) => {
    const step = e.shiftKey && fineKeys ? keyStep / 5 : keyStep;
    if (e.key === "ArrowUp" || e.key === "ArrowRight") { e.preventDefault(); nudge(step); }
    if (e.key === "ArrowDown" || e.key === "ArrowLeft") { e.preventDefault(); nudge(-step); }
  };

  return (
    <div className="knob" data-disabled={disabled || undefined}>
      <div className="knob-dial" style={g.vars}>
        {/* The knob itself (skirt, knurled top, turned-aluminium cap) is static CSS under the SVG;
            only the scale, the light pipe and the pointer change with the value. */}
        <span className="knob-body" aria-hidden="true" />
        <svg
          width={size}
          height={size}
          role="slider"
          tabIndex={disabled ? -1 : 0}
          aria-label={label}
          aria-valuemin={aria.min}
          aria-valuemax={aria.max}
          aria-valuenow={aria.now}
          aria-valuetext={valueText}
          aria-disabled={disabled}
          onPointerDown={onPointerDown}
          onPointerMove={onPointerMove}
          onPointerUp={onPointerUp}
          onPointerCancel={onPointerUp}
          onDoubleClick={() => !disabled && reset()}
          onKeyDown={onKeyDown}
        >
          <path className="knob-ticks" d={unlit} />
          <path className="knob-pipe-lip" d={arc(c, c + 0.6, g.pipe, START, START + SWEEP)} />
          <path className="knob-pipe" d={arc(c, c, g.pipe, START, START + SWEEP)} />
          <g className="knob-lit">
            <path className="halo" d={lit + valueArc} />
            <path className="line" d={lit + valueArc} />
            <path className="core" d={lit + valueArc} />
          </g>
          <line className="knob-groove-lip" x1={grooveFrom.x + 0.35} y1={grooveFrom.y + 0.5} x2={grooveTo.x + 0.35} y2={grooveTo.y + 0.5} />
          <line className="knob-groove" x1={grooveFrom.x} y1={grooveFrom.y} x2={grooveTo.x} y2={grooveTo.y} />
          <circle className="knob-lens-seat" cx={lens.x} cy={lens.y} r={g.lens * 1.35} />
          <circle className="knob-lens" cx={lens.x} cy={lens.y} r={g.lens} />
          <circle className="knob-lens-glint" cx={lens.x - g.lens * 0.3} cy={lens.y - g.lens * 0.35} r={g.lens * 0.3} />
        </svg>
      </div>
      <span className="knob-value-text">{valueText}</span>
      <span className="knob-label">{label}</span>
    </div>
  );
}

// Proportions of the knob for a given size (px): scale ticks at the rim, then the light pipe,
// then the skirt; the cap is a raised disc in the middle. Seen a little from above, so the top
// of the skirt and the cap sit slightly higher than its foot.
function knobGeometry(size: number) {
  const c = size / 2;
  const skirt = c - 7.4;
  const cap = skirt * 0.6;
  const topRise = skirt * 0.07;
  const capRise = skirt * 0.11;
  return {
    tickOuter: c - 0.6,
    tickMajor: c - 4.6,
    tickMinor: c - 3.4,
    pipe: c - 5.9,
    skirt,
    cap,
    topRise,
    capRise,
    lens: Math.max(1.1, size * 0.024),
    vars: {
      width: size,
      height: size,
      "--skirt": `${skirt}px`,
      "--cap": `${cap}px`,
      "--top-rise": `${topRise}px`,
      "--cap-rise": `${capRise}px`,
    } as React.CSSProperties,
  };
}


export interface ValueKnobProps {
  label: string;
  value: number;
  min: number;
  max: number;
  def: number;                      // double-click goes back here
  format: (v: number) => string;
  onChange: (v: number) => void;
  size?: number;
  disabled?: boolean;
  step?: number;                    // arrow keys: this much (default 1% of the range)
}

export function ValueKnob({ label, value, min, max, def, format, onChange, size = 40, disabled = false, step }: ValueKnobProps) {
  const range = max - min;
  const normalised = Math.min(1, Math.max(0, (value - min) / range));
  const set = (n: number) => onChange(min + Math.min(1, Math.max(0, n)) * range);

  return (
    <KnobFace
      label={label}
      normalised={normalised}
      valueText={format(value)}
      size={size}
      disabled={disabled}
      keyStep={step ? step / range : 0.01}
      fineKeys={!step}
      aria={{ min, max, now: Math.round(value * 100) / 100 }}
      set={set}
      begin={() => {}}
      end={() => {}}
      reset={() => onChange(def)}
    />
  );
}

