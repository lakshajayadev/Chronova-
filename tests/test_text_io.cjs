const assert = require("node:assert/strict");
const fs = require("node:fs");
const vm = require("node:vm");
const context = {window: {}};
vm.createContext(context);
vm.runInContext(fs.readFileSync("static/js/text_io.js", "utf8"), context);
const text = context.window.ChronovaText;
const examples = [
  ["one\r\ntwo\r\n", "one\ntwo\n", "one\r\ntwo\r\n"],
  ["one\r\ntwo\r\n", "one\nthree\n", "one\r\nthree\r\n"],
  ["one\rtwo\r", "one\nthree\n", "one\rthree\r"],
  ["α🙂\r\ntext\nlast\r", "α🙂\nTEXT\nlast\n", "α🙂\r\nTEXT\nlast\r"],
  ["a\r\nb\nc", "a\nb\nNEW\nc", "a\r\nb\nNEW\r\nc"],
  ["", "🙂\nnew", "🙂\nnew"],
  ["🙂\r\n", "🙃\n", "🙃\r\n"],
  ["a\r\nb", "", ""],
];
for (const [original, draft, expected] of examples) {
  assert.equal(text.applyDraft(original, draft), expected);
  assert.equal(text.normalize(text.applyDraft(original, draft)), draft);
}
console.log("8 text editor round-trip cases passed (Unicode, CRLF, LF, CR, mixed endings).");
