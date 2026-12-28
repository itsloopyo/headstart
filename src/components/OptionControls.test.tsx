// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { Segmented, Slider } from "./OptionControls";
import { HotkeyRecorder } from "./OptionValue";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
});

const OPTIONS = [
  { mode: "a", label: "First" },
  { mode: "b", label: "Second" },
  { mode: "c", label: "Third" },
];

function key(el: Element, init: KeyboardEventInit & { keyCode?: number }) {
  const e = new KeyboardEvent("keydown", { bubbles: true, cancelable: true, ...init });
  if (init.keyCode !== undefined) Object.defineProperty(e, "keyCode", { value: init.keyCode });
  act(() => {
    el.dispatchEvent(e);
  });
  return e;
}

describe("Segmented", () => {
  it("moves the choice with the arrow keys, round the ends", () => {
    const onPick = vi.fn();
    act(() => root.render(<Segmented label="Pick" options={OPTIONS} current="b" onPick={onPick} />));
    const group = container.querySelector('[role="radiogroup"]')!;
    key(group, { key: "ArrowRight" });
    expect(onPick).toHaveBeenLastCalledWith("c");
    key(group, { key: "ArrowLeft" });
    expect(onPick).toHaveBeenLastCalledWith("a");
    act(() => root.render(<Segmented label="Pick" options={OPTIONS} current="c" onPick={onPick} />));
    key(group, { key: "ArrowDown" });
    expect(onPick).toHaveBeenLastCalledWith("a");
  });

  it("steps from the focused choice when the write has not come back yet", () => {
    const onPick = vi.fn();
    act(() => root.render(<Segmented label="Pick" options={OPTIONS} current="b" onPick={onPick} />));
    const radios = [...container.querySelectorAll<HTMLButtonElement>('[role="radio"]')];
    act(() => radios[1].focus());
    key(radios[1], { key: "ArrowRight" });
    key(document.activeElement!, { key: "ArrowRight" });
    expect(onPick.mock.calls).toEqual([["c"], ["a"]]);
  });

  it("marks the current choice and leaves only it in the tab order", () => {
    act(() => root.render(<Segmented label="Pick" options={OPTIONS} current="b" onPick={() => {}} />));
    const radios = [...container.querySelectorAll('[role="radio"]')];
    expect(radios.map((r) => r.getAttribute("aria-checked"))).toEqual(["false", "true", "false"]);
    expect(radios.map((r) => r.getAttribute("tabindex"))).toEqual(["-1", "0", "-1"]);
  });
});

describe("Slider", () => {
  it("sends a number typed in its box once for Enter and then leaving the box", () => {
    const onSet = vi.fn();
    act(() => root.render(<Slider label="Lean" min={0} max={100} step={1} value={20} box={{ min: 0, max: 100, unit: "cm" }} revision={0} onSet={onSet} />));
    const box = container.querySelector<HTMLInputElement>('input[type="text"]')!;
    act(() => {
      Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!.call(box, "42");
      box.dispatchEvent(new Event("input", { bubbles: true }));
    });
    key(box, { key: "Enter" });
    act(() => {
      box.dispatchEvent(new FocusEvent("focusout", { bubbles: true }));
    });
    expect(onSet.mock.calls).toEqual([[42]]);
    // Typed back to where it was before that write came back, it is sent too.
    act(() => {
      Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!.call(box, "20");
      box.dispatchEvent(new Event("input", { bubbles: true }));
    });
    key(box, { key: "Enter" });
    expect(onSet.mock.calls).toEqual([[42], [20]]);
  });

  const setter = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!;
  function press(input: HTMLInputElement) {
    act(() => {
      input.dispatchEvent(new Event("pointerdown", { bubbles: true }));
    });
  }
  function move(input: HTMLInputElement, values: number[]) {
    for (const v of values) {
      act(() => {
        setter.call(input, String(v));
        input.dispatchEvent(new Event("input", { bubbles: true }));
      });
    }
  }
  function letGo(input: HTMLInputElement) {
    act(() => {
      input.dispatchEvent(new Event("pointerup", { bubbles: true }));
    });
  }
  function drag(input: HTMLInputElement, values: number[]) {
    press(input);
    move(input, values);
    letGo(input);
  }
  const range = () => container.querySelector<HTMLInputElement>('input[type="range"]')!;

  beforeEach(() => {
    vi.useFakeTimers();
  });
  afterEach(() => {
    vi.useRealTimers();
  });

  it("writes while it is dragged, so the game shows each step, and always writes where the drag ended", async () => {
    const onSet = vi.fn(() => Promise.resolve());
    act(() => root.render(<Slider label="Amount" min={0} max={100} step={1} value={20} onSet={onSet} />));
    const input = range();
    press(input);
    move(input, [25]);
    // The first step goes out at once, before the pointer is let go.
    expect(onSet.mock.calls).toEqual([[25]]);
    move(input, [30, 42]);
    // About 30 writes a second: the steps in between wait, and only the newest is sent.
    expect(onSet).toHaveBeenCalledTimes(1);
    await act(async () => {
      await vi.advanceTimersByTimeAsync(40);
    });
    expect(onSet.mock.calls).toEqual([[25], [42]]);
    move(input, [50]);
    letGo(input);
    await act(async () => {
      await vi.advanceTimersByTimeAsync(40);
    });
    expect(onSet.mock.calls).toEqual([[25], [42], [50]]);
  });

  it("never has two writes on their way at once", async () => {
    let finish: () => void = () => {};
    const onSet = vi.fn(() => new Promise<void>((resolve) => (finish = resolve)));
    act(() => root.render(<Slider label="Amount" min={0} max={100} step={1} value={20} onSet={onSet} />));
    const input = range();
    press(input);
    move(input, [25]);
    await act(async () => {
      await vi.advanceTimersByTimeAsync(100);
    });
    move(input, [30, 35]);
    await act(async () => {
      await vi.advanceTimersByTimeAsync(100);
    });
    expect(onSet.mock.calls).toEqual([[25]]);
    await act(async () => {
      finish();
      await vi.advanceTimersByTimeAsync(0);
    });
    expect(onSet.mock.calls).toEqual([[25], [35]]);
  });

  it("keeps the handle where the player has it while a write's answer comes back", async () => {
    const onSet = vi.fn(() => Promise.resolve());
    act(() => root.render(<Slider label="Amount" min={0} max={100} step={1} value={20} onSet={onSet} />));
    const input = range();
    press(input);
    move(input, [25, 42]);
    // The answer to the first write, a step behind the handle.
    act(() => root.render(<Slider label="Amount" min={0} max={100} step={1} value={25} revision={1} onSet={onSet} />));
    expect(input.value).toBe("42");
    letGo(input);
    await act(async () => {
      await vi.advanceTimersByTimeAsync(40);
    });
    act(() => root.render(<Slider label="Amount" min={0} max={100} step={1} value={42} revision={2} onSet={onSet} />));
    expect(input.value).toBe("42");
    // Once the drag is over the handle follows the value, as when the file was written elsewhere.
    act(() => root.render(<Slider label="Amount" min={0} max={100} step={1} value={60} revision={3} onSet={onSet} />));
    expect(input.value).toBe("60");
  });

  it("does not send the same value again on a keyup or blur", async () => {
    const onSet = vi.fn(() => Promise.resolve());
    act(() => root.render(<Slider label="Amount" min={0} max={100} step={1} value={20} onSet={onSet} />));
    const input = range();
    drag(input, [42]);
    act(() => {
      input.dispatchEvent(new KeyboardEvent("keyup", { bubbles: true }));
      input.dispatchEvent(new FocusEvent("focusout", { bubbles: true }));
    });
    await act(async () => {
      await vi.advanceTimersByTimeAsync(100);
    });
    expect(onSet).toHaveBeenCalledTimes(1);
  });

  it("writes the last step of a drag let go just before the slider goes away", async () => {
    const onSet = vi.fn(() => Promise.resolve());
    act(() => root.render(<Slider label="Amount" min={0} max={100} step={1} value={20} onSet={onSet} />));
    const input = range();
    press(input);
    move(input, [25, 42]);
    letGo(input);
    act(() => root.render(<></>));
    await act(async () => {
      await vi.advanceTimersByTimeAsync(0);
    });
    expect(onSet.mock.calls).toEqual([[25], [42]]);
  });

  it("writes where a drag had come to that is sent on release, as the slider goes away in the middle of it", async () => {
    const onSet = vi.fn(() => Promise.resolve());
    act(() => root.render(<Slider label="Amount" min={0} max={100} step={1} value={20} onRelease onSet={onSet} />));
    const input = range();
    press(input);
    move(input, [25, 42]);
    expect(onSet).not.toHaveBeenCalled();
    act(() => root.render(<></>));
    await act(async () => {
      await vi.advanceTimersByTimeAsync(0);
    });
    expect(onSet.mock.calls).toEqual([[42]]);
  });

  it("writes a value again after a write that left the file as it was", async () => {
    // The owner of the slider shows its own failure and passes the old value back unchanged.
    const onSet = vi.fn(() => Promise.resolve());
    act(() => root.render(<Slider label="Amount" min={0} max={100} step={1} value={20} onSet={onSet} />));
    const input = range();
    drag(input, [42]);
    await act(async () => {
      await vi.advanceTimersByTimeAsync(100);
    });
    expect(input.value).toBe("20");
    drag(input, [42]);
    await act(async () => {
      await vi.advanceTimersByTimeAsync(100);
    });
    expect(onSet.mock.calls).toEqual([[42], [42]]);
  });

  it("writes nothing for a click that leaves the value where it was", async () => {
    const onSet = vi.fn();
    act(() => root.render(<Slider label="Amount" min={0} max={100} step={1} value={20} onSet={onSet} />));
    const input = range();
    drag(input, []);
    drag(input, [20]);
    await act(async () => {
      await vi.advanceTimersByTimeAsync(100);
    });
    expect(onSet).not.toHaveBeenCalled();
  });
});

describe("HotkeyRecorder", () => {
  const keys = [
    { name: "Y", vk: 0x59 },
    { name: "End", vk: 0x23 },
  ];

  function start(onSet = vi.fn()) {
    act(() => root.render(<HotkeyRecorder label="Toggle" bindings={[{ modifiers: [], key: "End" }]} keys={keys} onSet={onSet} />));
    act(() => container.querySelector<HTMLButtonElement>('[aria-label="Add a key to Toggle"]')!.click());
    return { onSet, field: container.querySelector<HTMLButtonElement>('[aria-label^="Press the new key"]')! };
  }

  it("adds the combination pressed, ignoring a modifier on its own", () => {
    const { onSet, field } = start();
    key(field, { key: "Control", keyCode: 0x11, ctrlKey: true });
    expect(onSet).not.toHaveBeenCalled();
    const e = key(field, { key: "Y", keyCode: 0x59, ctrlKey: true, shiftKey: true });
    expect(e.defaultPrevented).toBe(true);
    expect(onSet).toHaveBeenCalledWith({
      kind: "hotkeys",
      value: [
        { modifiers: [], key: "End" },
        { modifiers: ["Ctrl", "Shift"], key: "Y" },
      ],
    });
  });

  it("refuses a key with no name and keeps listening", () => {
    const { onSet, field } = start();
    key(field, { key: ";", keyCode: 0xba });
    expect(onSet).not.toHaveBeenCalled();
    expect(container.textContent).toContain("HeadStart has no name for that key, so it can't be set here. Pick another key.");
    expect(container.querySelector('[aria-label^="Press the new key"]')).not.toBeNull();
  });

  it("ignores the repeat of the key that started recording", () => {
    const onSet = vi.fn();
    act(() =>
      root.render(<HotkeyRecorder label="Toggle" bindings={[{ modifiers: [], key: "End" }]} keys={[...keys, { name: "Enter", vk: 0x0d }]} onSet={onSet} />),
    );
    act(() => container.querySelector<HTMLButtonElement>('[aria-label="Add a key to Toggle"]')!.click());
    const field = container.querySelector<HTMLButtonElement>('[aria-label^="Press the new key"]')!;
    key(field, { key: "Enter", keyCode: 0x0d, repeat: true });
    expect(onSet).not.toHaveBeenCalled();
    expect(container.querySelector('[aria-label^="Press the new key"]')).not.toBeNull();
  });

  it("records the key an input method has, and cancels on its Escape", () => {
    const { onSet, field } = start();
    const e = key(field, { key: "Process", code: "KeyY", keyCode: 229, ctrlKey: true });
    expect(e.defaultPrevented).toBe(true);
    expect(onSet.mock.calls[0][0].value.at(-1)).toEqual({ modifiers: ["Ctrl"], key: "Y" });
    act(() => container.querySelector<HTMLButtonElement>('[aria-label="Add a key to Toggle"]')!.click());
    key(container.querySelector('[aria-label^="Press the new key"]')!, { key: "Process", code: "Escape", keyCode: 229 });
    expect(container.querySelector('[aria-label^="Press the new key"]')).toBeNull();
    expect(onSet).toHaveBeenCalledTimes(1);
  });

  it("cancels on Escape and gives the focus back to Add a key", () => {
    const { onSet, field } = start();
    key(field, { key: "Escape", keyCode: 0x1b });
    expect(onSet).not.toHaveBeenCalled();
    expect(container.querySelector('[aria-label^="Press the new key"]')).toBeNull();
    expect(document.activeElement?.getAttribute("aria-label")).toBe("Add a key to Toggle");
  });
});
