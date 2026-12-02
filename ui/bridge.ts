// How a Dark app's page talks to its C++ side (JUCE's WebBrowserComponent): native functions to call, events to
// listen to. Outside the app (npm run dev in a browser) there is no JUCE: connectJuce() says so, and the app uses
// its mock instead.

export interface NativeLink {
  /** Calls a native function the app registered (withNativeFunction). */
  call(name: string, ...args: unknown[]): Promise<unknown>;
  /** Listens to an event the app emits (emitEventIfBrowserIsVisible). Returns a function that stops listening. */
  listen(event: string, fn: (payload: unknown) => void): () => void;
}

interface JuceBackend {
  addEventListener(id: string, fn: (payload: unknown) => void): unknown;
  removeEventListener(token: unknown): void;
}

/** The JUCE object the app injects into the page, or undefined in a plain browser. */
export const injectedJuce = () => (window as unknown as { __JUCE__?: { backend: JuceBackend } }).__JUCE__;

/** True inside the app (or plugin). */
export const insideJuce = () => injectedJuce() !== undefined;

/** The link to the app, or null in a plain browser. */
export async function connectJuce(): Promise<NativeLink | null> {
  const injected = injectedJuce();

  if (!injected) return null;

  const juce = await import("juce-framework-frontend");
  const fns = new Map<string, (...args: unknown[]) => Promise<unknown>>();

  return {
    call: (name, ...args) => {
      if (!fns.has(name)) fns.set(name, juce.getNativeFunction(name));
      return fns.get(name)!(...args);
    },
    listen: (event, fn) => {
      const token = injected.backend.addEventListener(event, fn);
      return () => injected.backend.removeEventListener(token);
    },
  };
}
