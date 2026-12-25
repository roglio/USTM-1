#ifndef WEBPAGE_H
#define WEBPAGE_H

/* Embedded chat webpage served by the ESP32 web server.
   Stored in flash (PROGMEM) to save SRAM. */
const char WEBPAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>USTM-1 &mdash; Grumpy Tsundere Chat</title>
<style>
  :root {
    --tsun-pink: #e91e63;
    --tsun-pink-dark: #c2185b;
    --bg: #fff0f5;
    --card: #ffffff;
    --user-bubble: #f8bbd0;
    --bot-bubble: #fce4ec;
    --text: #4a0e2e;
    --muted: #8d4e73;
  }
  * { box-sizing: border-box; margin: 0; padding: 0; }
  body {
    font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, Helvetica, Arial, sans-serif;
    background: var(--bg);
    color: var(--text);
    display: flex;
    flex-direction: column;
    height: 100vh;
    overflow: hidden;
  }
  header {
    background: var(--tsun-pink-dark);
    color: #fff;
    padding: 10px 16px;
    text-align: center;
    font-weight: 700;
    letter-spacing: 0.5px;
    box-shadow: 0 2px 6px rgba(0,0,0,0.15);
  }
  header .mdns {
    font-size: 0.78rem;
    opacity: 0.92;
    margin-top: 4px;
    display: block;
  }
  header .mdns a { color: #ffc8dd; text-decoration: underline; }
  #status {
    font-size: 0.72rem;
    padding: 4px 16px;
    background: #f3e5f5;
    color: #6a1b9a;
    text-align: center;
    border-bottom: 1px solid #e1bee7;
  }
  #chat {
    flex: 1;
    overflow-y: auto;
    padding: 16px;
    display: flex;
    flex-direction: column;
    gap: 10px;
  }
  .msg {
    max-width: 78%;
    padding: 10px 14px;
    border-radius: 16px;
    font-size: 0.95rem;
    line-height: 1.45;
    word-wrap: break-word;
    animation: fadeIn 0.25s ease;
  }
  @keyframes fadeIn { from { opacity: 0; transform: translateY(6px); } to { opacity: 1; transform: none; } }
  .msg.user {
    align-self: flex-end;
    background: var(--user-bubble);
    border-bottom-right-radius: 4px;
    color: #7a1f45;
  }
  .msg.bot {
    align-self: flex-start;
    background: var(--bot-bubble);
    border-bottom-left-radius: 4px;
    color: #6d2241;
    border: 1px solid #f8bbd0;
  }
  .msg.bot::before { content: "USTM-1: "; font-weight: 700; color: var(--tsun-pink-dark); }
  .msg.user::after { content: " \u26a1"; font-size: 0.75em; }
  .typing {
    align-self: flex-start;
    font-size: 0.85rem;
    color: var(--muted);
    font-style: italic;
    padding: 6px 14px;
    max-width: 78%;
  }
  .error {
    align-self: center;
    background: #ffcdd2;
    color: #b71c1c;
    padding: 8px 14px;
    border-radius: 12px;
    font-size: 0.88rem;
    max-width: 80%;
    text-align: center;
  }
  footer {
    padding: 12px 16px;
    background: #fff;
    border-top: 1px solid #f8bbd0;
    display: flex;
    gap: 8px;
    align-items: center;
  }
  #input {
    flex: 1;
    padding: 10px 14px;
    border: 2px solid #f48fb1;
    border-radius: 24px;
    outline: none;
    font-size: 0.95rem;
    color: var(--text);
  }
  #input:focus { border-color: var(--tsun-pink-dark); }
  button.send {
    background: var(--tsun-pink-dark);
    color: #fff;
    border: none;
    border-radius: 24px;
    padding: 0 20px;
    font-weight: 700;
    cursor: pointer;
    font-size: 0.95rem;
  }
  button.send:active { background: var(--tsun-pink); }
  button.send:disabled { opacity: 0.6; cursor: not-allowed; }
  .hint {
    font-size: 0.7rem;
    color: var(--muted);
    text-align: center;
    padding: 6px 16px 2px;
  }
</style>
</head>
<body>
<header>
  USTM-1 <span style="font-weight:400;font-size:0.82rem;opacity:0.9">&middot; native MXFP4 W4A8</span>
  <span class="mdns">mDNS: <a id="mdnsLink" href="http://grumpy.local">grumpy.local</a></span>
</header>
<div id="status">Wi&ndash;Fi: connecting&hellip;</div>
<div id="chat"></div>
<div class="typing" id="typing" style="display:none">USTM-1 is typing&hellip;</div>
<div class="error" id="error" style="display:none"></div>
<footer>
  <input type="text" id="input" placeholder="Say something (she&rsquo;ll be grumpy)&hellip;" autocomplete="off">
  <button class="send" id="send">Send</button>
</footer>
<div class="hint">Powered by ESP32 &bull; 155k-param native MXFP4 LLM &bull; grumpy.local</div>

<script>
  const chatEl = document.getElementById('chat');
  const inputEl = document.getElementById('input');
  const sendBtn = document.getElementById('send');
  const typingEl = document.getElementById('typing');
  const errorEl = document.getElementById('error');
  const statusEl = document.getElementById('status');
  const mdnsLink = document.getElementById('mdnsLink');

  // Update mDNS link if page reports a different host
  function setMdns(host) {
    if (!host) return;
    mdnsLink.href = 'http://' + host + '.local';
    mdnsLink.textContent = host + '.local';
  }

  function append(msg, cls) {
    const div = document.createElement('div');
    div.className = 'msg ' + cls;
    div.textContent = msg;
    chatEl.appendChild(div);
    chatEl.scrollTop = chatEl.scrollHeight;
  }

  function showError(msg) {
    errorEl.textContent = msg;
    errorEl.style.display = 'block';
    chatEl.scrollTop = chatEl.scrollHeight;
  }

  function setTyping(on) { typingEl.style.display = on ? 'block' : 'none'; }

  async function sendMessage() {
    const text = inputEl.value.trim();
    if (!text) return;
    inputEl.value = '';
    sendBtn.disabled = true;
    setTyping(true);
    showError('');
    append(text, 'user');

    try {
      const res = await fetch('/chat', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ message: text })
      });
      let reply = '';
      if (res.ok) {
        const data = await res.json();
        reply = data.reply || '(no reply)';
      } else {
        reply = 'Server error (' + res.status + ')';
      }
      setTyping(false);
      append(reply, 'bot');
    } catch (e) {
      setTyping(false);
      showError('Failed to reach USTM-1. Is grumpy.local reachable?');
    } finally {
      sendBtn.disabled = false;
      inputEl.focus();
    }
  }

  sendBtn.addEventListener('click', sendMessage);
  inputEl.addEventListener('keypress', function (e) {
    if (e.key === 'Enter') sendMessage();
  });

  // Periodically check server status / mDNS hint
  setInterval(async () => {
    try {
      const r = await fetch('/status', { cache: 'no-store' });
      if (r.ok) {
        const d = await r.json();
        statusEl.textContent = 'Wi&ndash;Fi: ' + (d.ip || 'connected') + ' &middot; mDNS: ' + (d.mdns || 'grumpy.local');
        statusEl.style.color = '#6a1b9a';
        if (d.mdns) setMdns(d.mdns);
      }
    } catch (e) {
      statusEl.textContent = 'Wi&ndash;Fi: not reachable';
      statusEl.style.color = '#b71c1c';
    }
  }, 5000);

  inputEl.focus();
</script>
</body>
</html>
)rawliteral";

#endif /* WEBPAGE_H */
