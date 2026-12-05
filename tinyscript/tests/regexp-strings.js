// Properties of strings and \q{...} strings under the v flag: longest first, set operations, the empty string, i and lookbehind.
const out = [];
const t = (re, s) => { const m = re.exec(s); out.push(m ? JSON.stringify(m[0]) : "null"); };
t(/\p{RGI_Emoji}/v, "x👨‍👩‍👧‍👦y");
t(/^\p{RGI_Emoji}$/v, "🇫🇷");
t(/^\p{RGI_Emoji}$/v, "👍🏽");
t(/^\p{RGI_Emoji}$/v, "⌚");
t(/^\p{Emoji_Keycap_Sequence}$/v, "1️⃣");
t(/^\p{RGI_Emoji}+$/v, "😀🇯🇵👍🏽");
t(/^[\q{abc|ab|a}]$/v, "ab");
t(/[\q{abc|ab|a}]/v, "abcd");
t(/^[\q{abc|ab}--\q{abc}]$/v, "abc");
t(/^[\q{abc|ab}--\q{abc}]$/v, "ab");
t(/^[\p{RGI_Emoji_Flag_Sequence}&&\q{🇫🇷|xy}]$/v, "🇫🇷");
t(/^[\p{RGI_Emoji_Flag_Sequence}&&\q{🇫🇷|xy}]$/v, "xy");
t(/^[\q{}a]$/v, "");
t(/^[\q{ABC}]$/vi, "abc");
t(/(?<=[\q{ab|c}])x/v, "abx");
let e1 = ""; try { new RegExp("[^\\q{ab}]", "v"); } catch (e) { e1 = e.name; }
let e2 = ""; try { new RegExp("\\P{RGI_Emoji}", "v"); } catch (e) { e2 = e.name; }
let e3 = ""; try { new RegExp("[^\\q{a}]", "v"); e3 = "ok"; } catch (e) { e3 = e.name; }
console.log(out.join(" "), e1, e2, e3);
