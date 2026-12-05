// The client surfaces' portable part (slice 11): the scripts objects a server serves and clients hold, plugin scripts
// that register themselves, a client host kept connected and current, a host's loaded plugins, themes, and messages and
// languages.
// Messages as data live in the kernel since slice 15 (a denial carries one); re-exported here, where they were.
export { MessageSchema } from "../contracts/message.js";
export { followActiveLanguage, hostLanguage } from "./active-language.js";
export { followActiveTheme } from "./active-theme.js";
export { startClient, } from "./client.js";
export { keepConnected, } from "./connection.js";
export { formatNumber, formatTime } from "./format.js";
export { createLanguage } from "./language.js";
export { LoadedFacets } from "./loaded.js";
export { LocaleChoice, localeChoiceFacet } from "./locale-choice.js";
export { defineMessages, renderMessage, } from "./messages.js";
export { evaluateRegistered, REGISTER, registeredSource, } from "./registered.js";
export { ScriptSet, ScriptsState, TuiScripts, WebScripts } from "./scripts.js";
export { ThemeChoice, themeChoiceFacet } from "./theme-choice.js";
export { activeTheme, BASE_ROLES, FALLBACK_THEMES, Themes, terminalColor, themesFacet, themeVariables, } from "./themes.js";
export { Translations, translationsFacet, } from "./translations.js";
//# sourceMappingURL=index.js.map