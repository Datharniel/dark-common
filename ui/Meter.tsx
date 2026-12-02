// The LED-ladder level meter behind glass (Dark Growl's input/output, Dark Pride's tracks and master).
// The look is in hardware.css (.level-meter). Each app works out the levels; this draws them.

export const METER_TOP_DB = 6;
export const METER_BOTTOM_DB = -60;

/** A linear gain as dB, held at the meter's bottom. */
export const meterDb = (gain: number) => (gain > 0 ? Math.max(METER_BOTTOM_DB, 20 * Math.log10(gain)) : METER_BOTTOM_DB);

/** How far up the meter a level in dB lights (0-1). */
export const meterFraction = (db: number) => Math.min(1, Math.max(0, (db - METER_BOTTOM_DB) / (METER_TOP_DB - METER_BOTTOM_DB)));

export interface MeterBar {
  db: number;    // what's lit
  hold?: number; // the peak-hold tick, dB (none if left out)
}

interface MeterProps {
  bars: MeterBar[];   // one per channel
  clip: boolean;
  label: string;      // for screen readers
  valueDb: number;    // what a screen reader is told
  clipTitle?: string;
  className?: string; // e.g. "mini"
  height?: number;    // px, the bars' height (otherwise the CSS's)
}

export function LevelMeterView({ bars, clip, label, valueDb, clipTitle, className, height }: MeterProps) {
  return (
    <div className={className ? `level-meter ${className}` : "level-meter"} role="meter" aria-label={label}
         aria-valuemin={METER_BOTTOM_DB} aria-valuemax={METER_TOP_DB} aria-valuenow={Math.round(valueDb)}
         style={height ? ({ "--bar-height": `${height}px` } as React.CSSProperties) : undefined}>
      <span className="clip" data-on={clip} title={clipTitle} />
      <div className="bars">
        {bars.map((bar, i) => (
          <div key={i} className="bar">
            <div className="fill" style={{ height: `${meterFraction(bar.db) * 100}%` }} />
            {bar.hold !== undefined && <div className="hold" style={{ bottom: `${meterFraction(bar.hold) * 100}%` }} />}
          </div>
        ))}
      </div>
    </div>
  );
}
