// A cold read of one built page by Gemini, a reader with none of the
// writer's context: mise run copy:read (mise/tasks/copy/read) calls it with
// the page's Markdown (build/site/<path>/index.md) and the descriptions of
// the audiences it is written for, and records what it prints.
//
//   node tools/copy-read.mjs --page build/site/index.md --audiences audiences.txt [--model gemini-4-hydrogen]
//
// It prints JSON: {"model": ..., "findings": [{"quote", "rule", "why"}]}.
// GEMINI_API_KEY comes from 1Password through fnox (the root fnox.toml).
import { readFileSync } from 'node:fs';
import { parseArgs } from 'node:util';

const { values } = parseArgs({ options: {
  page: { type: 'string' }, audiences: { type: 'string' }, model: { type: 'string', default: 'gemini-4-hydrogen' },
} });
const key = process.env.GEMINI_API_KEY;
if (!key) { console.error('copy-read: no GEMINI_API_KEY (run it through fnox: mise run copy:read)'); process.exit(2); }

// The lines for agents at the top of the Markdown are not the page's copy.
const page = readFileSync(values.page, 'utf8').split('\n')
  .filter((line) => !/^(<!-- https?:|Kind: |Voice: )/.test(line)).join('\n');
const audiences = values.audiences ? readFileSync(values.audiences, 'utf8') : '';

// The failures the maintainer found again and again (the copywriting skill's
// references/failures.md, 1, 3, 9, 12, 20, 23 and 24): what a writer who
// knows the example cannot see in their own page.
const prompt = `You read a page of a developer tool's website cold. You know nothing about the product except what the page itself says, and you are one of the readers described below. Report ONLY definite problems of these kinds, each with the exact words:

- "instance-headline": the page's headline or a section heading names one instance of something (an order, the chat session, a payment) as if the reader already had it, instead of the reader's own world (their application, their backend, their process) or the section's finding. Examples introduced as examples ("each order, payment or chat session of your application") are fine.
- "undefined-reference": a "the", "this", "its" or a term (a product concept such as actor, host, statechart, store, chart, the program, the tabs) that the reader meets before the page has introduced or explained it in words this reader knows. Judge by what THIS reader knows (below), and only by text earlier on the page. A link's text alone does not explain a term.
- "solution-without-problem": a feature or mechanism stated without the problem it solves for the reader, where the problem is not obvious to this reader.
- "pointer-sentence": a sentence that only points at the next block ("Here is the code:") without saying what it shows.
- "unshown-claim": a sentence before a code block, output or table that claims something the block does not show.
- "label-heading": a headline or heading that names a topic ("Memory", "How it works") instead of a benefit or a finding.

Do not report style, tone, length, word choice, missing detail or anything else. Do not report a problem you are unsure of. Code blocks are the page's code: read them only to check "unshown-claim".

Answer with JSON only: {"findings": [{"quote": "<the exact words>", "rule": "<one of the kinds above>", "why": "<one sentence>"}]}. An empty list when there are none.

THE READERS THIS PAGE IS WRITTEN FOR:
${audiences}

THE PAGE (Markdown):
${page}`;

const body = {
  contents: [{ role: 'user', parts: [{ text: prompt }] }],
  generationConfig: { maxOutputTokens: 65536, responseMimeType: 'application/json', thinkingConfig: { thinkingLevel: 'high' } },
};
const response = await fetch(`https://generativelanguage.googleapis.com/v1beta/models/${values.model}:generateContent`, {
  method: 'POST', headers: { 'content-type': 'application/json', 'x-goog-api-key': key }, body: JSON.stringify(body),
});
const answer = await response.json();
if (!response.ok) { console.error(`copy-read: Gemini answered ${response.status}: ${JSON.stringify(answer).slice(0, 400)}`); process.exit(2); }
const text = answer.candidates?.[0]?.content?.parts?.filter((part) => !part.thought).map((part) => part.text).join('') ?? '';
let findings;
try { ({ findings } = JSON.parse(text)); } catch { console.error(`copy-read: not JSON: ${text.slice(0, 400)}`); process.exit(2); }
console.log(JSON.stringify({ model: values.model, findings }));
