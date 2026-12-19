# Browser check without hardware (optional)

`fake-serial.js` replaces `navigator.serial` with a port that answers like
the firmware and, once the page starts a scan, plays back the lines in
`window.__demoLines`. `demo-lines.js` generates such lines: a non-RF4CE
frame, a complete pairing with three key seeds and secured ZRC 1.0 key
presses (Channel Up with repeats, Volume Up, Digit 1).

```sh
node test/browser/demo-lines.js > /tmp/demo.json
npm run serve
```

With Playwright: `page.add_init_script('window.__demoLines = ' + demo)`,
then `page.add_init_script(path='test/browser/fake-serial.js')`, open
`http://localhost:8000/`, click **Connect serial port**. Expected: the scan
locks on channel 15, the pairing yields a link key, and the key history
shows Channel Up ×3, Volume Up, Digit 1.

This is not part of `npm test`; it needs a Chromium browser and Playwright.
