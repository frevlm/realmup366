export const up366Captcha = `<!doctype html>
<html lang="zh-CN">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>天学网滑块验证</title>
  <style>body { margin: 0; } #challenge { width: min(100%, 320px); }</style>
</head>
<body>
  <div id="challenge"></div>
  <script src="https://cdn.dingxiang-inc.com/ctu-group/captcha-ui/index.js"></script>
  <script>
    const send = (type, token) => window.parent.postMessage({ type, token }, '*');
    try {
      window._dx.Captcha(document.getElementById('challenge'), {
        appId: '7ff2c9564a6337c829d08ce0f0e52453',
        success: (token) => send('up366-captcha-solved', token),
      });
    } catch {
      send('up366-captcha-error');
    }
  </script>
</body>
</html>`;
