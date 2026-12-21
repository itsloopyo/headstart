// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { Safety, t } from "@/lib/i18n";
import type { PluginState } from "@/lib/ipc";
import { Warning } from "./AnticheatWarning";

/** What the player accepts about TruckersMP before HeadStart puts its plugin in a game, a point each. */
export function PluginPoints({ id }: { id: string }) {
  return (
    <ul id={id} className="list-disc space-y-2 pl-5 text-sm text-ink">
      <li>
        <Safety k="plugin.warning.never" />
      </li>
      <li>
        <Safety k="plugin.warning.stays" />
      </li>
      <li>
        <Safety k="plugin.warning.remove" />
      </li>
    </ul>
  );
}

/** The offer's words before its last: how it works, the warning, and the notice the game shows. */
export function PluginOffer({ id }: { id: string }) {
  return (
    <div className="space-y-3 text-sm text-ink">
      <p>{t("plugin.offer.why")}</p>
      <p className="font-semibold">
        <Safety k="plugin.warning.title" />
      </p>
      <PluginPoints id={id} />
      <p>{t("plugin.prompt")}</p>
    </div>
  );
}

/** What keeps head tracking out of the player's game profiles, with the game set up. */
export function PluginProfiles({ state }: { state: PluginState }) {
  return (
    <>
      {state.profiles === 0 && state.skipped.length === 0 && <p className="text-sm text-caution">{t("plugin.no_profile")}</p>}
      {state.skipped.map((file) => (
        <p key={file} className="selectable text-sm text-caution">
          {t("plugin.controls_unread", { file })}
        </p>
      ))}
    </>
  );
}

/**
 * Play's offer to set up a game that loads HeadStart's plugin itself, until the player has.
 * Accepting sets it up and starts it; Start without head tracking starts it as it is; Escape
 * starts nothing.
 */
export function PlayPluginOffer({ name, state, onStart, onClose }: { name: string; state: PluginState; onStart: (setUp: boolean) => void; onClose: () => void }) {
  return (
    <Warning
      title={t("plugin.offer.title", { game: name })}
      body={
        <div className="space-y-3">
          <PluginOffer id="acwarn-what" />
          <PluginProfiles state={state} />
        </div>
      }
      working={false}
      problem={null}
      onEscape={onClose}
      decline={{ label: "anticheat.warning.start_without", act: () => onStart(false) }}
      accept={{ label: "plugin.offer.start", act: () => onStart(true) }}
    />
  );
}
