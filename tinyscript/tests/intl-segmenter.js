// Intl.Segmenter: grapheme clusters, words and sentences (UAX #29), containing, and iteration.
function show(segments) {
    const out = [];
    for (const s of segments) out.push(JSON.stringify(s.segment) + "@" + s.index + (s.isWordLike === undefined ? "" : s.isWordLike ? "w" : "-"));
    return out.join(" ");
}

export function main() {
    const graphemes = new Intl.Segmenter("en");
    console.log(JSON.stringify(graphemes.resolvedOptions()));
    console.log(show(graphemes.segment("e\u0301a👍🏽🇩🇪x\r\n👨‍👩‍👧")));
    console.log(show(graphemes.segment("")));
    const words = new Intl.Segmenter("en", { granularity: "word" });
    console.log(JSON.stringify(words.resolvedOptions()));
    console.log(show(words.segment("The quick (\"brown\") fox can't jump 32.3 feet, right?")));
    console.log(show(words.segment("e.g. U.S.A. 3,000.5 don't_stop ア")));
    const sentences = new Intl.Segmenter("en", { granularity: "sentence" });
    console.log(show(sentences.segment("Hello there. How are you? I'm fine! Mr. Smith said \"Go.\" then left.\nNew line")));

    const segments = words.segment("Hello, world");
    const at = segments.containing(8);
    console.log(at.segment, at.index, at.input, at.isWordLike);
    console.log(segments.containing(5).segment, segments.containing(-1), segments.containing(12), segments.containing().segment);
    console.log(segments.containing(1.7).index, segments.containing("3").segment);

    const iterator = segments[Symbol.iterator]();
    console.log(Object.prototype.toString.call(iterator), typeof iterator.next, iterator[Symbol.iterator]() === iterator);
    const first = iterator.next();
    console.log(JSON.stringify(first));
    console.log([...segments].length, Array.from(segments, (s) => s.segment).join("|"));
    console.log(Object.getPrototypeOf(segments) === Object.getPrototypeOf(graphemes.segment("x")));
    console.log(Object.prototype.toString.call(graphemes), Intl.Segmenter.supportedLocalesOf(["en-US", "zz"]).join());
    console.log(Intl.Segmenter.length, Intl.Segmenter.prototype.segment.length, Intl.Segmenter.name);
    try { new Intl.Segmenter("en", { granularity: "line" }); } catch (error) { console.log(error.name); }
    try { Intl.Segmenter(); } catch (error) { console.log(error.name); }
    try { Intl.Segmenter.prototype.segment.call({}, "x"); } catch (error) { console.log(error.name); }
    return 0;
}
