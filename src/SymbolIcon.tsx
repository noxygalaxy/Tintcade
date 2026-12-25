export default function SymbolIcon({
  src,
  slot,
}: {
  src: string;
  slot?: string;
}) {
  return (
    <span
      slot={slot}
      aria-hidden="true"
      className="symbol-icon"
      dangerouslySetInnerHTML={{ __html: src }}
    />
  );
}
