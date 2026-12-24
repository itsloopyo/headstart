// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import React from "react";
import ReactDOM from "react-dom/client";
import { getCurrentWindow } from "@tauri-apps/api/window";
import { App } from "./App";
import { AlertWindow } from "./components/AlertWindow";
import { onWindows } from "./lib/system";
import { watchTyping } from "./lib/typing";
import "./styles.css";

// Headstart's window in front of a game (src-tauri/src/alert.rs) shows its alert alone. It has
// no text field, and no Mica behind it.
const alert = getCurrentWindow().label === "alert";

if (!alert) watchTyping();

// Only Windows draws Mica behind the window.
if (alert || !onWindows()) document.documentElement.classList.add("no-mica");

ReactDOM.createRoot(document.getElementById("root")!).render(<React.StrictMode>{alert ? <AlertWindow /> : <App />}</React.StrictMode>);
