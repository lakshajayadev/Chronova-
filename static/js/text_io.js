/* Preserve untouched line endings when translating a normalized textarea draft
   back to stored text. Browser editing values use LF and UTF-16 positions. */
window.ChronovaText = {
  normalize(text) { return text.replace(/\r\n?/g, "\n"); },
  applyDraft(original, draft) {
    const normalized = this.normalize(original);
    if (normalized === draft) return original;
    let prefix = 0, suffix = 0;
    while (prefix < Math.min(normalized.length, draft.length) && normalized[prefix] === draft[prefix]) prefix++;
    const limit = Math.min(normalized.length, draft.length) - prefix;
    while (suffix < limit && normalized[normalized.length - suffix - 1] === draft[draft.length - suffix - 1]) suffix++;
    const offsets = [0];
    for (let i = 0; i < original.length; i++) {
      if (original[i] === "\r" && original[i + 1] === "\n") i++;
      offsets.push(i + 1);
    }
    const newline = original.includes("\r\n") ? "\r\n" :
      original.includes("\r") && !original.includes("\n") ? "\r" : "\n";
    const middle = draft.slice(prefix, draft.length - suffix).replace(/\n/g, newline);
    return original.slice(0, offsets[prefix]) + middle + original.slice(offsets[normalized.length - suffix]);
  }
};
