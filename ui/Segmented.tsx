// A row of keys where one is down (a radio group): Dark Growl's Live/Studio, Dark Pride's Tempo/Free.
// The look is in hardware.css (.segmented).

interface SegmentedProps {
  choices: string[];
  index: number;
  onSelect: (index: number) => void;
  label: string;        // for screen readers
  hints?: string[];     // a tooltip per choice
  disabled?: boolean;
  className?: string;   // e.g. "tiny"
  title?: string;
}

export function SegmentedView({ choices, index, onSelect, label, hints, disabled, className, title }: SegmentedProps) {
  return (
    <div className={className ? `segmented ${className}` : "segmented"} role="radiogroup" aria-label={label} title={title}>
      {choices.map((choice, i) => (
        <button key={choice} type="button" role="radio" aria-checked={index === i} title={hints?.[i]} disabled={disabled}
                onClick={() => onSelect(i)}>
          {choice}
        </button>
      ))}
    </div>
  );
}
