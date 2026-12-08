// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Writes src/lib/gameNames.json: each game's names in Steam's store in Headstart's languages, by
// Steam app id, where they are not the English one. Run it when a game is added: pixi run game-names.

import { readdirSync, readFileSync, writeFileSync } from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), "..");
const STEAM = {
  "zh-CN": "schinese", ru: "russian", uk: "ukrainian", es: "spanish", "pt-BR": "brazilian", de: "german", fr: "french", ja: "japanese",
  pl: "polish", ko: "koreana", tr: "turkish", "zh-TW": "tchinese", th: "thai", it: "italian", cs: "czech",
};
const languages = JSON.parse(readFileSync(path.join(root, "locales", "languages.json"), "utf8")).map((l) => l.code).filter((c) => c !== "en");
const unnamed = languages.filter((c) => !STEAM[c]);
if (unnamed.length) throw new Error(`Steam's name for ${unnamed.join(", ")} is not listed here`);

// Names a localised store page's own text gives the game where the page's title is not that name.
// Each was read in context on the page: it names this game and not its series, and it is copied from
// the text. Never add one from anywhere else. Where it is not the game's own page, the line says which.
const FROM_PAGE_TEXT = {
  220: { "zh-CN": "半衰期2", "zh-TW": "戰慄時空 2" }, // Half-Life 2
  400: { "zh-CN": "传送门", "zh-TW": "傳送門", ko: "포털" }, // Portal; Chinese from Valve's pages of 550 and 620
  550: { "zh-CN": "求生之路 2", "zh-TW": "惡靈勢力 2" }, // Left 4 Dead 2
  620: { "zh-CN": "传送门 2", "zh-TW": "傳送門 2", ko: "포털 2" }, // Portal 2; zh-CN from its soundtrack's page, 323180
  4000: { ko: "개리-모드" }, // Garry's Mod
  12210: { ja: "グランド・セフト・オートⅣ" }, // Grand Theft Auto IV
  57300: { "zh-CN": "失忆症：黑暗后裔", ru: "Amnesia: Призрак прошлого" }, // Amnesia: The Dark Descent; ru from its maker's page of SOMA, 282140
  110800: { ja: "L.A.ノワール" }, // L.A. Noire
  205100: { "zh-TW": "冤罪殺機" }, // Dishonored
  301970: { "zh-CN": "作弊达人", "zh-TW": "作弊达人" }, // Screencheat; both from the zh-TW page, whose text is in simplified characters
  343860: { "zh-CN": "塔科马" }, // Tacoma
  362890: { "zh-CN": "黑山", "zh-TW": "黑山基地" }, // Black Mesa
  379430: { "zh-CN": "天国：拯救", ko: "킹덤 컴: 딜리버런스" }, // Kingdom Come: Deliverance
  501300: { ja: "フィンチ家の奇妙な屋敷でおきたこと", ko: "워트 리메인스 오브 에디스 핀치" }, // What Remains of Edith Finch
  505230: { "zh-CN": "瘟疫2", ru: "Мор" }, // Pathologic 2
  548430: { ko: "딥 락 갤럭틱" }, // Deep Rock Galactic
  612880: { "zh-CN": "德军总部II：新巨像" }, // Wolfenstein II: The New Colossus
  653530: { ru: 'Возвращение "Обра Динн"' }, // Return of the Obra Dinn
  815370: { "zh-TW": "綠色地獄", ja: "緑色の地獄" }, // Green Hell
  892970: { ko: "발헤임" }, // Valheim
  1091500: { "zh-TW": "電馭叛客 2077", ko: "사이버펑크 2077" }, // Cyberpunk 2077
  1174180: { ja: "レッド・デッド・リデンプション2" }, // Red Dead Redemption 2
  1211020: { "zh-TW": "晃晃人生", ja: "ウォブリー・ライフ", ko: "워블리 라이프" }, // Wobbly Life
  1382070: { ja: "ビューファインダー", ko: "뷰파인더" }, // Viewfinder
  1546970: { ja: "グランド・セフト・オートIII" }, // Grand Theft Auto III
  1547000: { ja: "グランド・セフト・オート：サンアンドレアス" }, // Grand Theft Auto: San Andreas
  1920490: { // The Outer Worlds: Spacer's Choice Edition
    "zh-CN": "天外世界：太空人之选",
    "zh-TW": "天外世界：太空人之選版",
    ja: "アウター・ワールド: スペーサーズチョイス エディション",
    ko: "아우터 월드: Spacer’s Choice 에디션",
    ru: "The Outer Worlds: издание «Просто космос»",
  },
  2012840: { "zh-TW": "傳送門 RTX 版", ru: "Portal с RTX" }, // Portal with RTX
  2369390: { "zh-CN": "孤岛惊魂 6", "zh-TW": "極地戰嚎 6", ja: "ファークライ6", ko: "파 크라이 6" }, // Far Cry 6
  2677660: { ru: "Индиана Джонс и великий круг" }, // Indiana Jones and the Great Circle
};

const ids = new Set();
for (const backend of readdirSync(path.join(root, "native"), { withFileTypes: true }).filter((d) => d.isDirectory())) {
  let files = [];
  try {
    files = readdirSync(path.join(root, "native", backend.name, "profiles"));
  } catch (e) {
    if (e.code !== "ENOENT") throw e;
  }
  for (const f of files.filter((f) => f.endsWith(".toml"))) {
    const text = readFileSync(path.join(root, "native", backend.name, "profiles", f), "utf8");
    for (const m of text.matchAll(/^\s*steam\s*=\s*(.+)$/gm)) for (const id of m[1].split("#")[0].matchAll(/\d+/g)) ids.add(Number(id[0]));
  }
}

const strangers = Object.keys(FROM_PAGE_TEXT).filter((id) => !ids.has(Number(id)));
if (strangers.length) throw new Error(`no profile has Steam app ${strangers.join(", ")}, named in FROM_PAGE_TEXT`);

async function names(language) {
  const out = {};
  const all = [...ids];
  for (let i = 0; i < all.length; i += 50) {
    const input = { ids: all.slice(i, i + 50).map((appid) => ({ appid })), context: { language, country_code: "US" }, data_request: {} };
    const url = `https://api.steampowered.com/IStoreBrowseService/GetItems/v1/?input_json=${encodeURIComponent(JSON.stringify(input))}`;
    const answer = await fetch(url);
    if (!answer.ok) throw new Error(`${url} answered ${answer.status}`);
    for (const item of (await answer.json()).response.store_items) if (item.success === 1) out[item.appid] = item.name;
  }
  return out;
}

// Trademark signs, zero-width spaces, and the brackets and spaces round a whole name.
function plain(name) {
  const bare = name.replace(/[\u2122\u00ae\u200b]/g, "").replace(/\s+/g, " ").trim();
  return bare.replace(/^《([^《》]*)》$|^『([^『』]*)』$/, "$1$2").trim();
}

const english = await names("english");
const games = {};
for (const code of languages) {
  const titles = await names(STEAM[code]);
  for (const id of Object.keys(english)) {
    const found = [titles[id], FROM_PAGE_TEXT[id]?.[code]].filter((n) => n !== undefined).map(plain);
    const own = [...new Set(found)].filter((n) => n !== plain(english[id]));
    if (own.length) (games[id] ??= {})[code] = own;
  }
}
writeFileSync(path.join(root, "src", "lib", "gameNames.json"), `${JSON.stringify(games, null, 2)}\n`);
console.log(`${Object.keys(games).length} of ${ids.size} games have a name of their own in another language`);
