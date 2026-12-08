// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import React from "react";
import ReactDOM from "react-dom/client";
import { App } from "./App";
import { watchTyping } from "./lib/typing";
import "./styles.css";

watchTyping();

// Only Windows draws Mica behind the window.
if (!navigator.userAgent.includes("Windows")) document.documentElement.classList.add("no-mica");

ReactDOM.createRoot(document.getElementById("root")!).render(
  <React.StrictMode>
    <App />
  </React.StrictMode>,
);
