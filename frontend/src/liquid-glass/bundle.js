/* @ds-bundle: {"format":4,"namespace":"LiquidGlass","components":[]} */
/* 液体玻璃 WebGL renderer.
   LiquidGlass.mount(stage) fills the stage with one body of water and draws every .lg-glass element inside it as rigid
   frosted glass lying on that water. Every .lg-liquid element is a place where the glass is clear, so the same water shows.
   focus(el) sends the current there: the water around the element grows deeper.
   mount(stage, {load: true}) opens with the loading: on an empty stage a thin line of water draws every component where it
   stands, the component appears on its line, and the water spreads from the glass edges until it is one body. load(until)
   replays it; with a promise it starts when that settles.
   Components only move DOM elements; the renderer paints them. Without WebGL2 it returns null and the CSS look stays. */
(function () {
  var VS = '#version 300 es\nvoid main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(p*2.-1.,0,1);}';
  var FS = [
    '#version 300 es',
    'precision highp float;',
    'uniform vec2 R,M;uniform float D,T,RM,HC,DK,Fr,Fa;uniform float Lt,A[12];uniform vec3 LQ,INK,BC;uniform vec4 F;',
    'uniform vec4 G[12];uniform float Gr[12];uniform int Gn;',
    'uniform vec4 L[12];uniform float Lr[12];uniform int Ln;',
    'out vec4 o;',
    'const vec2 LD=vec2(-.5447,-.8386);',
    // loading: how much of the water has arrived here
    'float FL=1.;',
    'float st(float a,float b,float x){float t=clamp((x-a)/(b-a),0.,1.);return t*t*(3.-2.*t);}',
    // the one body of water: how deep it is here. Shallow at the top, deeper toward the bottom, a slow swell, and the current gathered under the focus
    'float dep(vec2 p){vec2 q=p/R;float s=T;',
    '  float d=mix(.02,mix(.52,.9,DK),st(.02,1.12,q.y*.68+q.x*.36))+.035*sin(p.x*.0042+s*.13+sin(p.y*.003)*1.5)*sin(p.y*.0051-s*.1);',
    '  vec2 a=p-F.zw,b=F.xy-F.zw;float h=clamp(dot(a,b)/max(dot(b,b),1.),0.,1.),g=mix(1.,h,min(1.,length(b)/240.)),e=length(a-b*h)/(Fr*mix(.62,1.,g));',
    '  return (d+Fa*mix(.55,1.,g)*exp(-e*e))*FL;}',
    // colour by depth: clear at the surface, pine green further down
    'vec3 wat(float d){float k=1.-exp(-d*1.12);return mix(mix(BC,LQ,k)*mix(vec3(1),vec3(.93,1.01,.995),k),mix(BC,pow(LQ,vec3(1.5,1.12,1.2)),k*.56),DK);}',
    // light gathered by the ripples: sharp through clear glass, gone behind frost
    'float cau(vec2 p){vec2 q=mod(p*.0088,6.28318)-250.,i=q;float c=1.,t=T*.22+23.;for(int n=0;n<4;n++){float k=t*(1.-3.5/float(n+1));i=q+vec2(cos(k-i.x)+sin(k+i.y),sin(k-i.y)+cos(k+i.x));c+=1./length(vec2(q.x/(sin(i.x+k)/.005),q.y/(cos(i.y+k)/.005)));}return clamp(pow(abs(1.17-pow(c/4.,1.4)),8.),0.,1.);}',
    // frosted glass tint: lighten in light theme, darken in dark theme, near-solid in high contrast
    'vec3 fr(vec3 g){vec3 d=mix(g,vec3(.09,.1,.095),.62),l=mix(g,vec3(1),.68);return mix(mix(l,d,DK),mix(vec3(.985,.98,.975),vec3(.07,.065,.06),DK),HC*.8);}',
    'float box(vec2 p,vec4 b,float r){vec2 q=abs(p-b.xy)-b.zw+r;return length(max(q,0.))+min(max(q.x,q.y),0.)-r;}',
    'float smin(float a,float b,float k){float h=max(k-abs(a-b),0.)/k;return min(a,b)-h*h*k*.25;}',
    // glass: plain union, so it stays rigid; liquid: smooth union, so it merges
    'float gs(vec2 p){float d=1e4;for(int i=0;i<12;i++){if(i>=Gn)break;d=min(d,box(p,G[i],Gr[i]));}return d;}',
    // Loading. A[i]: when the outline of glass i closes. From then the glass forms and water spreads from its edge, until all of it is one
    'float q(float a,float b){return st(a,b,Lt);}',
    'float net(vec2 p){float d=1e4;for(int i=0;i<12;i++){if(i>=Gn)break;float w=float(i)*1.7,f=q(A[i],A[i]+2.8);',
    '  d=smin(d,abs(box(p,G[i],Gr[i]))+1.-f*f*R.y*.7*(1.+.3*sin(p.x*.0061+w+Lt*.5)*sin(p.y*.0073-w)+.12*sin(p.x*.015-p.y*.012+Lt)),1.+260.*f);}return d;}',
    // a glass casts its shadow as it forms
    'float sh(vec2 p){float v=0.;for(int i=0;i<12;i++){if(i>=Gn)break;v=max(v,(1.-st(-6.,26.,box(p,G[i],Gr[i])))*q(A[i],A[i]+.5));}return v;}',
    'float gv(vec2 p){if(Lt>9.)return 1.;float d=1e4,v=0.;for(int i=0;i<12;i++){if(i>=Gn)break;float b=box(p,G[i],Gr[i]);if(b<d){d=b;v=q(A[i],A[i]+.5);}}return v;}',
    // k: the nearest drop. Thin bars never merge
    'float lsh(vec2 p,out int k){float d=1e4,n=1e4;k=0;for(int i=0;i<12;i++){if(i>=Ln)break;float b=box(p,L[i],Lr[i]);if(b<n){n=b;k=i;}d=min(L[i].z,L[i].w)<6.?min(d,b):smin(d,b,26.);}return d;}',
    'float ls(vec2 p){int k;return lsh(p,k);}',
    'void main(){',
    '  vec2 p=vec2(gl_FragCoord.x,R.y*D-gl_FragCoord.y)/D;',
    '  float lip=0.;if(Lt<9.){float n=net(p),f=q(2.7,4.3);FL=mix(1.-exp(min(n,0.)/(R.y*.2)),1.,f);lip=st(1.,-5.,n)*exp(min(n,0.)/60.)*.1*(1.-f);FL+=lip;}',
    '  float d0=dep(p);vec3 c=wat(d0)+cau(p)*mix(.07,.035,DK)*st(0.,.5,d0);',
    '  FL-=lip;',
    '  float dg=gs(p);',
    '  c*=1.-mix(.1,.34,DK)*sh(p-vec2(0,9));',
    '  if(dg<1.){',
    '    vec2 e=vec2(1,0);',
    '    vec2 n=normalize(vec2(gs(p+e)-gs(p-e),gs(p+e.yx)-gs(p-e.yx))+1e-6);',
    '    float t=clamp(-dg/16.,0.,1.),s=pow(1.-t,3.),lm=0.;',
    '    vec3 g=fr(wat(dep(p-n*s*30.)));',
    '    int k;float l0=lsh(p,k);vec4 nb=L[k];float hl=min(nb.z,nb.w);',
    '    float wb=(sin(p.x*.05+T*.8)+sin(p.y*.07-T*.6))*.6*(1.-RM)*min(1.,hl/40.),dl=max(l0+wb,dg+1.);',
    '    if(dl<2.&&hl>.5){',
    '      float thin=st(9.,6.,hl);',
    '      vec2 ln=normalize(vec2(ls(p+e)-ls(p-e),ls(p+e.yx)-ls(p-e.yx))+1e-6);',
    // the glass is clear here: the same water, unfrosted, lensed inward at the rim and deeper where the drop is thicker
    '      float x=clamp(-dl/min(16.,hl*.9),0.,1.),th=sqrt(1.-(1.-x)*(1.-x)),up=max(dot(ln,LD),0.),dn=max(dot(ln,-LD),0.);',
    '      vec2 w=p-ln*(1.-th)*24.;',
    '      float dd=dep(w)+mix(.3,.55,DK)*(.35+.65*th)*FL;',
    '      vec3 lc=wat(dd)+cau(w)*mix(.16,.1,DK);',
    '      lc+=(pow(up,4.)*st(0.,.1,x)*st(.4,.12,x)*.45+dn*dn*st(.05,.3,x)*st(.9,.35,x)*.1)*(1.-lc)*mix(1.,.55,DK)*FL;',
    // a thin bar is a channel the water seeps into: no rim light, and it thins out toward its tip
    '      float tip=1.-.75*pow(clamp((p.x-nb.x)/max(nb.z,1.)*.5+.5,0.,1.),3.);',
    '      lc=mix(lc,wat(dd+mix(.18,.7,DK)*FL),thin);',
    '      lm=mix(st(.7,-.7,dl),st(.8,-2.2,dl)*tip,thin);',
    '      lm*=st(0.,.3,FL);g=mix(g,clamp(lc,0.,1.),lm);',
    '    }',
    // high contrast only: a clear line so the shape stays legible
    '    g=mix(g,LQ,st(1.6,0.,abs(dl+.8))*.9*HC);',
    '    g+=.05*exp(-length(p-M)/110.);',
    // the glass rim light steps back over liquid, so a filled glass keeps one edge
    '    g+=s*(pow(max(dot(n,LD),0.),1.5)*.8+pow(max(dot(n,-LD),0.),2.)*.35)*mix(.75,.4,HC)*mix(.6,.8,DK)*(1.-.7*lm);',
    '    float ed=st(1.6,0.,abs(dg+.9));',
    '    g=mix(g+ed*mix(.18,.7,HC)*DK,mix(g,INK,ed*mix(.2,.5,HC)),1.-DK);',
    '    c=mix(c,g,st(.75,-.75,dg)*gv(p));',
    '  }',
    '  o=vec4(c,1);',
    '}'
  ].join('\n');

  // Loading. Every component on the stage gets its own thin line, exactly where it stands: glass, boxes and pills their outline,
  // dividers themselves, text and pictures the line under them. Nothing shows before its line is complete, and what sits in
  // a glass or a box starts only when that one is closed. A glass that clips its content is a picture frame: it appears as one
  function parts(stage, cv) {
    var out = [], b = stage.getBoundingClientRect();
    // the page's own entrances would show things before their line: they are over at once
    stage.getAnimations({ subtree: true }).forEach(function (a) { if (a.effect.getComputedTiming().endTime < 1e5) a.finish(); });
    (function walk(el, from, f) {
      if (el == cv || el.hidden) return;
      var c = getComputedStyle(el), r = el.getBoundingClientRect();
      if (c.opacity == 0 || c.visibility != 'visible' || c.display == 'none') return;
      if (el != stage && r.width >= .5 && r.height >= .5) {
        var glass = el.matches('.lg-glass'), frame = glass && c.overflow == 'hidden', wet = el.matches('.lg-liquid'), solid = [c, getComputedStyle(el, '::before'), getComputedStyle(el, '::after')].some(function (k, i) { return !(i && k.content == 'none') && (!/, 0\)|transparent/.test(k.backgroundColor) || k.backgroundImage != 'none' || k.boxShadow != 'none'); });
        var text = [].some.call(el.childNodes, function (n) { return n.nodeType == 3 && n.data.trim(); });
        var side = ['Top', 'Right', 'Bottom', 'Left'].filter(function (s) { return parseFloat(c['border' + s + 'Width']); });
        var kind = glass ? 'glass' : wet ? 'wet' : solid ? 'box' : side.length ? 'side' : text ? 'text' : el.matches('svg,img,video,canvas,input,textarea') ? 'pic' : '';
        if (kind) {
          // top to bottom, and a little left to right; inside a glass or a box the same again, once it is closed
          var s = Math.max(.1, Math.min(1.9, .1 + 1.5 * (r.top - b.top) / b.height + .2 * (r.left - b.left) / b.width), from ? from.s + from.d + .55 * (r.top - f.top) / f.height + .3 * (r.left - f.left) / f.width : 0);
          var d = glass ? .45 + Math.min(.35, (r.width + r.height) / 4000) : .25 + .3 * r.width / b.width;
          var p = { el: el, kind: kind, side: side, s: s, d: d };
          // the browser shows the element; the loading clock drives it
          if (text || frame || (!glass && !wet)) {
            p.a = el.animate(kind == 'side' && !text ? [{ borderColor: 'transparent' }, {}] : [{ opacity: 0 }, {}], { delay: (s + d) * 1000, duration: 300, easing: 'ease-out', fill: 'backwards' });
            p.a.pause(); p.a.currentTime = 0;
          }
          out.push(p);
          if (text || frame || kind == 'pic') return;
          if (kind != 'side') { from = p; f = r; }
        }
      }
      [].forEach.call(el.children, function (k) { walk(k, from, f); });
    })(stage);
    return out;
  }
  // The lines of one component, each a path and its length
  function lines(p, b) {
    var r = p.el.getBoundingClientRect(), x = r.left - b.left, y = r.top - b.top, w = r.width, h = r.height, c = getComputedStyle(p.el), out = [];
    var seg = function (x0, y0, x1, y1) { var q = new Path2D(); q.moveTo(x0, y0); q.lineTo(x1, y1); out.push([q, Math.hypot(x1 - x0, y1 - y0)]); };
    if (p.kind == 'text') {
      var g = document.createRange(), q, x0 = -1e5, x1 = 1e5; g.selectNodeContents(p.el);
      // no line where the text itself is cut off
      for (var e = p.el; e && !e.matches('.lg-stage'); e = e.parentElement) if (getComputedStyle(e).overflowX != 'visible') { var v = e.getBoundingClientRect(); x0 = Math.max(x0, v.left); x1 = Math.min(x1, v.right); }
      var rows = [].reduce.call(g.getClientRects(), function (a, t) {
        if (q && t.top < q[2] - 4) { q[0] = Math.min(q[0], t.left); q[1] = Math.max(q[1], t.right); q[2] = Math.max(q[2], t.bottom); } else a.push(q = [t.left, t.right, t.bottom]);
        return a;
      }, []);
      rows.forEach(function (q) { var f = Math.round(q[2] - b.top) + .5; seg(Math.max(q[0], x0) - b.left, f, Math.min(q[1], x1) - b.left, f); });
    } else if (p.kind == 'side') p.side.forEach(function (s) {
      if (s == 'Top' || s == 'Bottom') seg(x, s == 'Top' ? y + .5 : y + h - .5, x + w, s == 'Top' ? y + .5 : y + h - .5); else seg(s == 'Left' ? x + .5 : x + w - .5, y, s == 'Left' ? x + .5 : x + w - .5, y + h);
    }); else if (w < 3) seg(x + w / 2, y, x + w / 2, y + h);
    else if (h < 12 && w > h * 2) seg(x, y + h / 2, x + w, y + h / 2);
    else if (p.kind == 'pic') seg(x, Math.round(y + h) + 2.5, x + w, Math.round(y + h) + 2.5);
    else [-1, 1].forEach(function (z) {
      var q = new Path2D(), m = x + w / 2, e = m + z * (w / 2 - .75), t = y + .75, f = y + h - .75, a = Math.max(0, Math.min(parseFloat(c.borderTopLeftRadius) || 0, w / 2, h / 2) - .75);
      q.moveTo(m, t); q.arcTo(e, t, e, y + h / 2, a); q.arcTo(e, f, m, f, a); q.lineTo(m, f);
      out.push([q, w + h - 3 - (4 - Math.PI) * a]);
    });
    return out;
  }

  var ease = function (a, b, t) { t = Math.max(0, Math.min(1, (t - a) / (b - a))); return t * t * (3 - 2 * t); };

  function mount(stage, opt) {
    stage.removeAttribute('data-load');
    var cv = document.createElement('canvas'), gl = cv.getContext('webgl2', { antialias: false, alpha: false });
    if (!gl) return null;
    var pr = gl.createProgram();
    [[gl.VERTEX_SHADER, VS], [gl.FRAGMENT_SHADER, FS]].forEach(function (s) {
      var sh = gl.createShader(s[0]); gl.shaderSource(sh, s[1]); gl.compileShader(sh); gl.attachShader(pr, sh);
    });
    gl.linkProgram(pr);
    if (!gl.getProgramParameter(pr, gl.LINK_STATUS)) { console.warn(gl.getProgramInfoLog(pr)); return null; }
    gl.useProgram(pr);
    var U = {};
    'Lt A R M D T RM HC DK LQ INK BC F Fr Fa G Gr Gn L Lr Ln'.split(' ').forEach(function (k) { U[k] = gl.getUniformLocation(pr, k); });
    cv.className = 'lg-canvas'; cv.setAttribute('aria-hidden', 'true');
    stage.prepend(cv); stage.classList.add('lg-gl');

    // Colours come from the tokens, resolved through a hidden probe so aliases and themes work
    var probe = document.createElement('i'); probe.hidden = true; stage.appendChild(probe);
    var col = function (v) { probe.style.color = v; return (getComputedStyle(probe).color.match(/[\d.]+/g) || [0, 0, 0]).slice(0, 3).map(Number); };
    var P, W = 1, H = 1;
    var pal = function () { P = { bg: col('var(--bg)'), lq: col('var(--liquid)'), ink: col('var(--text)') }; P.dk = P.bg[0] < 128; };

    var size = function () {
      var r = stage.getBoundingClientRect(), d = Math.min(devicePixelRatio || 1, 1.5);
      W = Math.max(1, r.width); H = Math.max(1, r.height);
      cv.width = Math.round(W * d); cv.height = Math.round(H * d); gl.viewport(0, 0, cv.width, cv.height);
      pal();
    };
    new ResizeObserver(size).observe(stage);
    new MutationObserver(size).observe(document.documentElement, { attributes: true, attributeFilter: ['data-theme', 'class'] });
    matchMedia('(prefers-color-scheme: dark)').addEventListener('change', size);

    var M = [-999, -999];
    stage.addEventListener('pointermove', function (e) { var r = stage.getBoundingClientRect(); M = [e.clientX - r.left, e.clientY - r.top]; });
    stage.addEventListener('pointerleave', function () { M = [-999, -999]; });

    var GA = new Float32Array(48), GR = new Float32Array(12), LA = new Float32Array(48), LR = new Float32Array(12);
    var shapes = function (sel, A, Rr, els) {
      var n = 0, b = stage.getBoundingClientRect();
      stage.querySelectorAll(sel).forEach(function (el) {
        var r = el.getBoundingClientRect();
        if (n >= 12 || r.width < 1 || r.height < 1) return;
        A.set([r.left - b.left + r.width / 2, r.top - b.top + r.height / 2, r.width / 2, r.height / 2], n * 4); if (els) els[n] = el;
        Rr[n++] = Math.min(parseFloat(getComputedStyle(el).borderTopLeftRadius) || 0, r.width / 2, r.height / 2);
      });
      return n;
    };
    var rm = matchMedia('(prefers-reduced-motion: reduce)'), hc = matchMedia('(prefers-contrast: more)');
    var vis = true, raf = 0, t0 = performance.now();
    // The current: deeper water gathers under the focused element. Its head arrives first and its tail follows, both without overshoot
    var goal = null, head = null, tail = null, amp = 0, last = 0, reach = 200;
    var current = function (now) {
      var dt = Math.min(.25, (now - last) / 1000); last = now;
      if (goal && goal.isConnected) {
        var b = stage.getBoundingClientRect(), r = goal.getBoundingClientRect(), x = r.left - b.left + r.width / 2, y = r.top - b.top + r.height / 2;
        if (r.width) {
          if (!head || rm.matches) { head = [x, y, 0, 0]; tail = [x, y, 0, 0]; reach = 160 + Math.min(r.width, 640) * .3; }
          for (; dt > 0; dt -= .016) [[head, 22, 9.4], [tail, 9, 6]].forEach(function (s) {
            var p = s[0], h = Math.min(dt, .016);
            p[2] += (s[1] * (x - p[0]) - s[2] * p[2]) * h; p[3] += (s[1] * (y - p[1]) - s[2] * p[3]) * h; p[0] += p[2] * h; p[1] += p[3] * h;
          });
          reach += (160 + Math.min(r.width, 640) * .3 - reach) * .06;
        }
      }
      amp = head ? 1 : 0;
    };
    // Loading: lt is its clock, 99 when there is nothing to load
    var lt = 99, wait = false, AT = new Float32Array(12), END = 4.4, PACE = .6, pt = null, lc = null, glass = [];
    var load = function (until) {
      if (rm.matches) return;
      var go = function () { wait = false; };
      // the lines follow the text, so they wait for its fonts
      clear(); pt = parts(stage, cv); lt = 0; wait = true; Promise.race([Promise.all([document.fonts.ready, until]), new Promise(function (r) { until || setTimeout(r, 1000); })]).then(go, go);
    };
    var clear = function () { pt && pt.forEach(function (p) { p.a && p.a.cancel(); }); pt = null; };
    var loading = function (dt) {
      // read again until the clock starts, so content that comes in meanwhile is hidden too
      if (!pt || lt == 0) { clear(); pt = parts(stage, cv); }
      if (!lc) { lc = document.createElement('canvas'); lc.className = 'lg-canvas'; cv.after(lc); }
      if (lc.width != cv.width || lc.height != cv.height) { lc.width = cv.width; lc.height = cv.height; }
      if (!wait) lt += Math.min(dt, .05) * PACE;
      var g = lc.getContext('2d'), k = cv.width / W, b = stage.getBoundingClientRect(), rgb = 'rgb(' + P.lq + ')';
      g.setTransform(k, 0, 0, k, 0, 0); g.clearRect(0, 0, W, H); g.lineCap = 'round'; g.strokeStyle = g.fillStyle = rgb;
      pt.forEach(function (p) {
        if (p.a) p.a.currentTime = lt * 1000;
        var u = (lt - p.s) / p.d, q = ease(0, 1, u), fade = 1 - ease(1, p.kind == 'glass' ? 1.9 : 1.6, u), i = glass.indexOf(p.el);
        if (i >= 0) AT[i] = p.s + p.d;
        if (u <= 0 || fade <= 0) return;
        (p.l = p.l || lines(p, b)).forEach(function (l) {
          // a hair-thin trail that swells into a round drop at its head
          var at = q * l[1], dash = function (n, w, a) { g.globalAlpha = a * fade; g.lineWidth = w; g.setLineDash([Math.min(n, at), 1e5]); g.lineDashOffset = Math.min(n, at) - at; g.stroke(l[0]); };
          dash(1e5, 1, .6);
          if (q < 1) { dash(48, 1.2, .8); dash(26, 1.5, 1); dash(10, 2, 1); dash(.01, 3.2, 1); }
        });
      });
      if (lt < END || pt.some(function (p) { return lt < p.s + p.d + .3; })) return;
      clear(); lc.remove(); lc = null; lt = 99;
    };
    var frame = function (now) {
      raf = 0; if (!vis) return;
      var dt = (now - last) / 1000; current(now);
      var gn = shapes('.lg-glass', GA, GR, glass), ln = shapes('.lg-liquid', LA, LR);
      // other glass on the stage than the lines were read from: start over if that is right at the start, else just finish
      if (pt && glass.slice(0, gn).some(function (el) { return !pt.some(function (p) { return p.el == el; }); })) { clear(); lt = lt < 1 ? 0 : END; }
      if (lt < 99) loading(dt);
      gl.uniform1f(U.Lt, lt); gl.uniform1fv(U.A, AT);
      gl.uniform2f(U.R, W, H); gl.uniform1f(U.D, cv.width / W); gl.uniform2f(U.M, M[0], M[1]);
      gl.uniform1f(U.T, rm.matches ? 0 : (now - t0) / 1000); gl.uniform1f(U.RM, rm.matches ? 1 : 0);
      gl.uniform1f(U.HC, hc.matches || document.documentElement.classList.contains('hc') ? 1 : 0);
      gl.uniform1f(U.DK, P.dk ? 1 : 0);
      gl.uniform3fv(U.LQ, P.lq.map(function (v) { return v / 255; })); gl.uniform3fv(U.INK, P.ink.map(function (v) { return v / 255; }));
      gl.uniform3fv(U.BC, P.bg.map(function (v) { return v / 255; }));
      gl.uniform4f(U.F, head ? head[0] : 0, head ? head[1] : 0, tail ? tail[0] : 0, tail ? tail[1] : 0); gl.uniform1f(U.Fr, reach); gl.uniform1f(U.Fa, amp * (P.dk ? .6 : .42));
      gl.uniform4fv(U.G, GA); gl.uniform1fv(U.Gr, GR); gl.uniform1i(U.Gn, gn);
      gl.uniform4fv(U.L, LA); gl.uniform1fv(U.Lr, LR); gl.uniform1i(U.Ln, ln);
      gl.drawArrays(gl.TRIANGLES, 0, 3);
      raf = requestAnimationFrame(frame);
    };
    new IntersectionObserver(function (es) { vis = es[0].isIntersecting; if (vis && !raf) raf = requestAnimationFrame(frame); }).observe(stage);
    size();
    if (opt && opt.load) load(opt.load.then && opt.load);
    last = t0; raf = requestAnimationFrame(frame);
    return { canvas: cv, focus: function (el) { goal = el; }, load: load };
  }

  window.LiquidGlass = { mount: mount };
})();
