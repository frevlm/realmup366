/* @ds-bundle: {"format":4,"namespace":"LiquidGlass","components":[]} */
/* 液体玻璃 WebGL renderer.
   LiquidGlass.mount(stage) fills the stage with one body of water and draws every .lg-glass element inside it as rigid
   frosted glass lying on that water. Every .lg-liquid element is a place where the glass is clear, so the same water shows.
   focus(el) sends the current there: the water around the element grows deeper.
   Components only move DOM elements; the renderer paints them. Without WebGL2 it returns null and the CSS look stays. */
(function () {
  var VS = '#version 300 es\nvoid main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(p*2.-1.,0,1);}';
  var FS = [
    '#version 300 es',
    'precision highp float;',
    'uniform vec2 R,M;uniform float D,T,RM,HC,DK,Fr,Fa;uniform vec3 LQ,INK,BC;uniform vec4 F;',
    'uniform vec4 G[12];uniform float Gr[12];uniform int Gn;',
    'uniform vec4 L[12];uniform float Lr[12];uniform int Ln;',
    'out vec4 o;',
    'const vec2 LD=vec2(-.5447,-.8386);',
    'float st(float a,float b,float x){float t=clamp((x-a)/(b-a),0.,1.);return t*t*(3.-2.*t);}',
    // the one body of water: how deep it is here. Shallow at the top, deeper toward the bottom, a slow swell, and the current gathered under the focus
    'float dep(vec2 p){vec2 q=p/R;float s=T;',
    '  float d=mix(.02,mix(.52,.9,DK),st(.02,1.12,q.y*.68+q.x*.36))+.035*sin(p.x*.0042+s*.13+sin(p.y*.003)*1.5)*sin(p.y*.0051-s*.1);',
    '  vec2 a=p-F.zw,b=F.xy-F.zw;float h=clamp(dot(a,b)/max(dot(b,b),1.),0.,1.),g=mix(1.,h,min(1.,length(b)/240.)),e=length(a-b*h)/(Fr*mix(.62,1.,g));',
    '  return d+Fa*mix(.55,1.,g)*exp(-e*e);}',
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
    // k: the nearest drop. Thin bars never merge
    'float lsh(vec2 p,out int k){float d=1e4,n=1e4;k=0;for(int i=0;i<12;i++){if(i>=Ln)break;float b=box(p,L[i],Lr[i]);if(b<n){n=b;k=i;}d=min(L[i].z,L[i].w)<6.?min(d,b):smin(d,b,26.);}return d;}',
    'float ls(vec2 p){int k;return lsh(p,k);}',
    'void main(){',
    '  vec2 p=vec2(gl_FragCoord.x,R.y*D-gl_FragCoord.y)/D;',
    '  float d0=dep(p);vec3 c=wat(d0)+cau(p)*mix(.07,.035,DK)*st(0.,.5,d0);',
    '  float dg=gs(p);',
    '  c*=1.-mix(.1,.34,DK)*(1.-st(-6.,26.,gs(p-vec2(0,9))));',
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
    '      float dd=dep(w)+mix(.3,.55,DK)*(.35+.65*th);',
    '      vec3 lc=wat(dd)+cau(w)*mix(.16,.1,DK);',
    '      lc+=(pow(up,4.)*st(0.,.1,x)*st(.4,.12,x)*.45+dn*dn*st(.05,.3,x)*st(.9,.35,x)*.1)*(1.-lc)*mix(1.,.55,DK);',
    // a thin bar is a channel the water seeps into: no rim light, and it thins out toward its tip
    '      float tip=1.-.75*pow(clamp((p.x-nb.x)/max(nb.z,1.)*.5+.5,0.,1.),3.);',
    '      lc=mix(lc,wat(dd+mix(.18,.7,DK)),thin);',
    '      lm=mix(st(.7,-.7,dl),st(.8,-2.2,dl)*tip,thin);',
    '      g=mix(g,clamp(lc,0.,1.),lm);',
    '    }',
    // high contrast only: a clear line so the shape stays legible
    '    g=mix(g,LQ,st(1.6,0.,abs(dl+.8))*.9*HC);',
    '    g+=.05*exp(-length(p-M)/110.);',
    // the glass rim light steps back over liquid, so a filled glass keeps one edge
    '    g+=s*(pow(max(dot(n,LD),0.),1.5)*.8+pow(max(dot(n,-LD),0.),2.)*.35)*mix(.75,.4,HC)*mix(.6,.8,DK)*(1.-.7*lm);',
    '    float ed=st(1.6,0.,abs(dg+.9));',
    '    g=mix(g+ed*mix(.18,.7,HC)*DK,mix(g,INK,ed*mix(.2,.5,HC)),1.-DK);',
    '    c=mix(c,g,st(.75,-.75,dg));',
    '  }',
    '  o=vec4(c,1);',
    '}'
  ].join('\n');

  function mount(stage) {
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
    'R M D T RM HC DK LQ INK BC F Fr Fa G Gr Gn L Lr Ln'.split(' ').forEach(function (k) { U[k] = gl.getUniformLocation(pr, k); });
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
    var shapes = function (sel, A, Rr) {
      var n = 0, b = stage.getBoundingClientRect();
      stage.querySelectorAll(sel).forEach(function (el) {
        var r = el.getBoundingClientRect();
        if (n >= 12 || r.width < 1 || r.height < 1) return;
        A.set([r.left - b.left + r.width / 2, r.top - b.top + r.height / 2, r.width / 2, r.height / 2], n * 4);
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
    var frame = function (now) {
      raf = 0; if (!vis) return;
      current(now);
      var gn = shapes('.lg-glass', GA, GR), ln = shapes('.lg-liquid', LA, LR);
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
    raf = requestAnimationFrame(frame);
    return { canvas: cv, focus: function (el) { goal = el; } };
  }

  window.LiquidGlass = { mount: mount };
})();
