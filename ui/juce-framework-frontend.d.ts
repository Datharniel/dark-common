// Minimal types for JUCE's frontend library (libs/JUCE/modules/juce_gui_extra/native/javascript).
// The shapes are described properly in juce.ts.
declare module "juce-framework-frontend" {
  export function getSliderState(name: string): any;
  export function getToggleState(name: string): any;
  export function getComboBoxState(name: string): any;
  export function getNativeFunction(name: string): (...args: unknown[]) => Promise<unknown>;
  export function getBackendResourceAddress(path: string): string;
}
