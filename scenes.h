#pragma once
// Each scene defines: float3 scene(float2 uv, float2 p)
//   uv  0..1, y up      p  centred, short side spans -0.5..0.5
//   uTime seconds       uMouse 0..1 (smoothed, y up)      uRes pixels
static const SceneDef kScenes[] = {
{"scene:aurora", "Northern Lights", R"(// Aurora curtains over a mountain lake
float ridge(float x,float s,float h){ return h*(fbm(float2(x*s,s*3.7))*1.3-.35); }

float3 sky(float2 q){
  float3 c=lerp(float3(.015,.05,.09),float3(.004,.008,.03),saturate(q.y*1.6));
  float2 g=q*70, id=floor(g); float2 r=hash2(id);
  float st=step(.93,r.x)*smoothstep(.12,0,length(frac(g)-.3-.4*r));
  c+=st*(.4+.6*sin(uTime*(1+2*r.y)+r.x*40))*float3(.8,.9,1);
  for(int i=0;i<3;i++){
    float k=i, t=uTime*(.05+.02*k);
    float x=q.x*(1.1+.3*k)+.35*fbm(float2(q.x*1.4+t,k*9+t*.6))+k*3.1;
    float base=.13+.07*k+.16*(fbm(float2(x*1.5+t,k*5.3))-.5)+.03*sin(x*3+uTime*.1);
    float d=q.y-base;
    float rays=.45+.55*noise(float2(x*22+t*9,k*7+uTime*.12));
    float curtain=smoothstep(-.012,.03,d)*exp(-max(d,0)*(5.5-k))*rays;
    float bright=smoothstep(.25,.75,fbm(float2(x*1.1-t*1.5,k*2+t)));
    float3 col=lerp(float3(.1,1,.5),float3(.45,.2,.95),saturate(d*3.2+.1*k));
    c+=curtain*bright*col*(1.15-.25*k);
  }
  return c;
}
float3 scene(float2 uv,float2 p){
  p.x+=(uMouse.x-.5)*.03;
  float2 q=float2(p.x,p.y+.2);
  float water=step(q.y,0);
  float2 s=q;
  if(water>0){ s.y=-q.y*1.1; s.x+=(noise(float2(q.x*18,q.y*130+uTime*.9))-.5)*.022*(1+8*-q.y); }
  float3 c=sky(s);
  float far=ridge(s.x+3,2.2,.2), near=ridge(s.x+9,3.1,.13);
  float mist=exp(-s.y*16)*.5;
  c=lerp(c,float3(.02,.055,.075),smoothstep(.003,-.003,s.y-far));
  c+=mist*float3(.02,.07,.07);
  c=lerp(c,float3(.006,.016,.026),smoothstep(.002,-.002,s.y-near));
  if(water>0) c=c*lerp(.72,.3,saturate(-q.y*2.6))+float3(.002,.007,.012);
  return c;
}
)"},
{"scene:nebula", "Deep Nebula", R"(// Drifting gas clouds with layered stars
float3 stars(float2 p,float n,float sz,float seed){
  float2 g=p*n, id=floor(g), f=frac(g)-.5, r=hash2(id+seed), o=(r-.5)*.7;
  float d=length(f-o), on=step(.72,hash(id*1.7+seed));
  float tw=.65+.35*sin(uTime*(.6+r.x*2)+r.y*30);
  float glow=sz/(d*d*900+sz)*smoothstep(.5,.1,d);
  return on*glow*tw*lerp(float3(1,.75,.55),float3(.6,.8,1),r.x);
}
float3 scene(float2 uv,float2 p){
  float2 m=(uMouse-.5);
  float t=uTime*.012;
  float2 q=rot(p,.35)*1.7+m*.06;
  float2 a=float2(fbm(q+t),fbm(q+float2(5.2,1.3)-t));
  float2 b=float2(fbm(q+3*a+float2(1.7,9.2)+t*1.3),fbm(q+3*a+float2(8.3,2.8)-t));
  float d=fbm(q+2.6*b);
  float band=exp(-pow(abs(rot(p,.5).y+.12*(a.x-.5))*1.7,2));
  float3 c=float3(.006,.008,.022);
  c+=band*pow(saturate(d*1.35),2.6)*lerp(float3(.08,.2,.75),float3(1,.28,.42),saturate(b.x*1.9-.45))*1.9;
  c+=band*pow(saturate(a.y*1.25),5)*float3(.25,.9,.95)*.9;
  c+=pow(saturate(d*b.y*2.1),5)*float3(1,.75,.45)*1.1*band;
  float dust=smoothstep(.42,.72,fbm(q*2.3+b*1.4+7));
  c*=1-.72*dust*band;
  c+=stars(p+m*.02,26,.10,1)*.7+stars(p+m*.05,13,.28,5)+stars(p+m*.1,6,.9,9)*1.1;
  return c/(1+c*.45);
}
)"},
{"scene:neon", "Neon Drive", R"(// Synthwave road into the sunset
float3 scene(float2 uv,float2 p){
  p.x+=(uMouse.x-.5)*-.04;
  float hz=-.06, y=p.y-hz;
  float3 c;
  if(y>0){
    c=lerp(float3(.55,.1,.42),float3(.03,.012,.11),saturate(pow(y*1.9,.62)));
    float2 g=p*60,id=floor(g); float2 r=hash2(id);
    c+=step(.95,r.x)*smoothstep(.14,0,length(frac(g)-.5))*(.5+.5*sin(uTime*r.y*3+r.x*50))*saturate(y*4);
    float2 s=p-float2(0,hz+.17); float d=length(s);
    float cut=s.y<.07 ? smoothstep(-.1,.1,sin((s.y-.07)*130+uTime*.8)+.95+(s.y-.07)*11) : 1;
    float sun=smoothstep(.212,.209,d)*cut;
    c=lerp(c,lerp(float3(1,.12,.5),float3(1,.82,.3),saturate(s.y*2.6+.5)),sun);
    c+=float3(.95,.2,.5)*.3*exp(-max(d-.2,0)*7);
    float h1=.15*fbm(float2(p.x*3.2+4,2))*smoothstep(.1,.75,abs(p.x))+.008;
    float h2=.24*fbm(float2(p.x*2.1+11,7))*smoothstep(.2,.95,abs(p.x));
    c=lerp(c,float3(.13,.035,.22),smoothstep(.0025,0,y-h2));
    c+=float3(.9,.2,.8)*.55*smoothstep(.004,0,abs(y-h2))*step(.02,h2);
    c=lerp(c,float3(.05,.012,.12),smoothstep(.0025,0,y-h1));
    c+=float3(.2,.85,1)*.6*smoothstep(.0035,0,abs(y-h1))*step(.016,h1);
  }else{
    float z=.11/max(-y,.0008);
    float2 w=float2(p.x*z*9,z*3.2+uTime*1.3);
    float2 fw=max(fwidth(w),.0001);
    float2 l=abs(frac(w-.5)-.5);
    float fade=exp(-z*.13);
    float2 ln=smoothstep(fw*1.1+.018,0,l), gl=exp(-l*13);
    c=lerp(float3(.2,.04,.22),float3(.02,.006,.06),saturate(-y*4));
    c+=(max(ln.x,ln.y)*float3(.95,.35,1)+(gl.x+gl.y)*.17*float3(.6,.15,1))*fade;
    float refl=exp(-pow(p.x*(3.3+2*-y),2))*(.55+.45*sin(y*190+uTime*3))*exp(y*5.5);
    c+=refl*float3(1,.3,.45)*.42;
  }
  c+=float3(1,.3,.6)*.32*exp(-abs(y)*32);
  return c;
}
)"},
{"scene:silk", "Liquid Silk", R"(// Folding, light-catching fabric
float H(float2 q,float t){
  [unroll]for(int i=1;i<6;i++){
    q.x+=.62/i*sin(i*1.25*q.y+t+i*1.7);
    q.y+=.52/i*cos(i*1.35*q.x-t*.8+i*.9);
  }
  return sin(q.x*1.3+q.y*1.5);
}
float3 scene(float2 uv,float2 p){
  float t=uTime*.11;
  float2 q=rot(p,-.5)*2.5+(uMouse-.5)*.35;
  float e=.006;
  float h=H(q,t), hx=H(q+float2(e,0),t)-h, hy=H(q+float2(0,e),t)-h;
  float3 n=normalize(float3(-hx/e*.34,-hy/e*.34,1));
  float3 L=normalize(float3(.5+(uMouse.x-.5),.65,.62)), V=float3(0,0,1);
  float dif=saturate(dot(n,L)), sp=pow(saturate(dot(reflect(-L,n),V)),26), rim=pow(1-n.z,2.2);
  float3 a=lerp(float3(.03,.07,.2),float3(.85,.2,.24),smoothstep(-.9,.95,h));
  a=lerp(a,float3(.98,.57,.28),smoothstep(.45,1,h)*.65);
  float3 c=a*(.1+.95*dif)+sp*float3(1,.86,.75)*.5+rim*float3(.12,.22,.62)*.5;
  return c*(1-.35*dot(p,p));
}
)"},
{"scene:rain", "Rainy Window", R"(// City lights through wet glass
float3 city(float2 p){
  float3 c=lerp(float3(.10,.075,.12),float3(.018,.032,.085),saturate(p.y*1.3+.45));
  c+=float3(.30,.13,.07)*exp(-pow((p.y+.2)*3.6,2));
  [loop]for(int l=0;l<3;l++){
    float n=2.6+l*1.9;
    float2 g=p*n+float2(l*3.3+uTime*.014*(l+1),l*1.7), id=floor(g);
    [loop]for(int k9=0;k9<9;k9++){
      float2 o=float2(k9%3-1,k9/3-1), r=hash2(id+o+l*31);
      float2 ctr=(id+o+.5+(r-.5)*.8-float2(l*3.3+uTime*.014*(l+1),l*1.7))/n;
      float d=length(frac(g)-.5-o-(r-.5)*.8), R=.24+.24*r.x;
      float on=step(.38,hash(id+o+l*7.7))*exp(-pow((ctr.y+.16)*3.1,2));
      float k=smoothstep(R,R-.05,d)*(.62+.38*smoothstep(R*.5,R,d));
      float3 w=r.y<.45?float3(1,.56,.2):r.y<.62?float3(1,.2,.16):r.y<.8?float3(.25,.75,1):float3(1,.86,.62);
      c+=k*on*w*(.62-.13*l)*(.82+.18*sin(uTime*(.4+r.x)+r.y*20));
    }
  }
  return c;
}
float runs(float2 p,float n,float t){
  float2 g=p*float2(n*2.2,n); float col=floor(g.x), h0=hash(float2(col,3.1));
  g.y+=t*(.10+.12*h0)+h0*9;
  float2 id=floor(g), r=hash2(id), f=frac(g);
  float x=.5+(r.x-.5)*.5+.09*sin(p.y*n*5+r.y*6)*sin(p.y*n*2.3);
  float T=frac(t*.17+r.y), y=.9-.8*(T<.8?pow(T/.8,2.2):1-(T-.8)/.2);
  float2 q=(f-float2(x,y))*float2(1/2.2,1);
  float R=.062+.03*r.x;
  float drop=sqrt(saturate(1-dot(q,q*float2(1,q.y>0?.45:1))/(R*R)));
  float above=step(y,f.y)*smoothstep(.98,y+.1,f.y);
  float by=frac(f.y*6.0)-.5, br=.028*above;
  float2 bq=float2((f.x-x)/2.2,by/6.0);
  float bead=sqrt(saturate(1-dot(bq,bq)/(br*br+1e-6)))*.5;
  return step(.25,hash(id+2.2))*max(drop,bead);
}
float specks(float2 p,float n,float t){
  float2 g=p*n, id=floor(g), r=hash2(id), q=frac(g)-.5-(r-.5)*.66;
  float life=frac(hash(id+9)+t*.03), R=(.045+.12*r.x*r.x)*smoothstep(0,.08,life)*smoothstep(1,.7,life);
  return sqrt(saturate(1-dot(q,q)/(R*R+1e-5)))*.55*step(.45,hash(id*1.3+5.5));
}
float glass(float2 p,float t){
  return max(max(runs(p,2.4,t),runs(p*1.5+3.7,2.6,t*1.2)*.8),max(specks(p,17,t),specks(rot(p,.6)+5.3,27,t)*.7));
}
float3 scene(float2 uv,float2 p){
  p.x+=(uMouse.x-.5)*.02;
  float t=uTime, e=.0016, h=glass(p,t);
  float2 n=float2(glass(p+float2(e,0),t)-h,glass(p+float2(0,e),t)-h)/e;
  n=clamp(n*.035,-1,1);
  float wet=smoothstep(0,.25,h);
  // One lookup per pixel: straight through dry glass, flipped and squeezed inside a drop.
  float inside=step(.02,h);
  float3 c=city(lerp(p,-p*.3+float2(0,-.17)+n*.42,inside))*lerp(.8,1.75,inside)+.01;
  c*=1-.4*wet*smoothstep(.6,1,length(n));
  c+=pow(saturate(dot(normalize(float3(-n,.7)),normalize(float3(-.45,.75,.5)))),18)*wet*.35;
  return c*(1-.45*dot(p,p));
}
)"},
{"scene:forest", "Firefly Forest", R"(// Misty pines with wandering fireflies
float pine(float2 p,float n,float seed,float H){
  float m=0;
  [unroll]for(int k=-1;k<=1;k++){
    float id=floor(p.x*n)+k; float2 r=hash2(float2(id,seed));
    float x=p.x-(id+.5+(r.x-.5)*.7)/n, h=H*(.55+.65*r.y);
    x+=.0035*sin(uTime*.5+id*2.1)*saturate(p.y/h);
    float y=p.y/h, j=frac(y*11+r.x);
    float w=(1-y)*.19*h*(.5+.62*(1-j))*step(.07,y);
    w=max(w,.008*h*step(y,1));
    m=max(m,smoothstep(.0028,-.0012,abs(x)-w)*step(y,1));
  }
  return m;
}
float3 scene(float2 uv,float2 p){
  float mx=uMouse.x-.5;
  float3 c=lerp(float3(.16,.33,.36),float3(.015,.045,.1),saturate(uv.y*1.15));
  float2 mp=p-float2(.2,.27); float md=length(mp);
  c+=float3(.85,.95,.9)*(smoothstep(.062,.059,md)*.85+.15*exp(-md*6));
  float2 sg=p*55,si=floor(sg); c+=step(.965,hash(si))*smoothstep(.15,0,length(frac(sg)-.5))*saturate(p.y*3)*.6;
  [unroll]for(int i=0;i<5;i++){
    float k=i/4.0;
    float2 q=float2(p.x+mx*.02*(i+1)+i*1.37,p.y+.5-.25*(1-k)-.035*noise(float2(p.x*2+i*7,i)));
    float3 tree=lerp(float3(.1,.25,.28),float3(.004,.014,.02),pow(k,.65));
    float m=max(pine(q,lerp(13,3.4,k),i*3.3,lerp(.24,.84,k)),step(q.y,.012));
    c=lerp(c,tree,m);
    float fog=fbm(float2(p.x*2.1+uTime*.018*(i+1),p.y*4+i*4))*exp(-abs(q.y-.03)*8);
    c=lerp(c,float3(.2,.4,.41),saturate(fog*.75*(1-k*.75)));
  }
  [unroll]for(int f=0;f<26;f++){
    float2 r=hash2(float2(f,3.7)), r2=hash2(float2(f,8.1));
    float asp=uRes.x/min(uRes.x,uRes.y);
    float2 o=float2((r.x-.5)*asp,-.46+.5*r.y*r.y);
    o+=float2(sin(uTime*(.16+.2*r2.x)+r.y*40)*.075,sin(uTime*(.21+.2*r2.y)+r.x*40)*.045);
    o.x+=mx*.05*(1+r2.x);
    float b=pow(.5+.5*sin(uTime*(.5+r2.x)+r2.y*30),3);
    float d=length(p-o);
    c+=b*(.0000085/(d*d+.0000065)+.05*exp(-d*38))*float3(1,.85,.3)*(.45+.75*r2.x);
  }
  return c;
}
)"},
{"scene:ocean", "Golden Ocean", R"(// Ray-marched sea at sunset
float wave(float2 p,int n){
  float h=0,a=.42,f=.55; float2 d=float2(1,.35);
  float t=uTime*.75;
  [loop]for(int i=0;i<n;i++){
    float x=dot(normalize(d),p)*f+t*(.9+.16*i);
    float w=exp(sin(x)-1);
    h+=w*a; p-=normalize(d)*w*cos(x)*a*.35;
    a*=.66; f*=1.47; d=rot(d,2.2+.37*i);
  }
  return h-.62;
}
float3 skyc(float3 r,float3 s){
  float y=max(r.y,0), sd=saturate(dot(r,s));
  float3 c=lerp(float3(1,.5,.24),float3(.14,.2,.42),1-exp(-y*5.2));
  c=lerp(c,float3(.05,.08,.22),saturate(y*1.5));
  float2 u=r.xz/(r.y+.16); float cl=smoothstep(.45,.85,fbm(u*.75+uTime*.008));
  c=lerp(c,lerp(float3(1,.55,.36),float3(.38,.27,.42),saturate(y*2.6)),cl*.62*smoothstep(0,.1,r.y));
  c+=float3(1,.55,.25)*(.34*pow(sd,7)+.7*pow(sd,90))+float3(1,.9,.7)*smoothstep(.9993,.9997,sd)*2;
  return c;
}
float3 scene(float2 uv,float2 p){
  float3 s=normalize(float3(.0,.085,1));
  float3 o=float3(uTime*.12,1.5+.06*sin(uTime*.5),uTime*.35);
  float3 r=normalize(float3(p.x+(uMouse.x-.5)*.1,p.y+.06+(uMouse.y-.5)*.04,1.15));
  float3 c=skyc(r,s);
  if(r.y<-.0005){
    float t=(o.y-.5)/-r.y, tm=(o.y+.62)/-r.y;
    [loop]for(int i=0;i<40;i++){ float3 q=o+r*t; float h=q.y-wave(q.xz,6); if(h<.002*t||t>tm) break; t+=max(h*.55,.004*t); }
    float3 q=o+r*t; float e=.004+.0016*t;
    float h=wave(q.xz,12);
    float3 n=normalize(float3(h-wave(q.xz+float2(e,0),12),e,h-wave(q.xz+float2(0,e),12)));
    n=normalize(lerp(n,float3(0,1,0),saturate(t*.011)));
    float fr=.03+.97*pow(1-saturate(dot(n,-r)),5);
    float3 rf=reflect(r,n); rf.y=abs(rf.y);
    float3 deep=float3(.01,.055,.095)+float3(.03,.16,.17)*saturate(h+.45)*.75;
    float3 w=lerp(deep,skyc(rf,s),fr);
    w+=float3(1,.62,.3)*pow(saturate(dot(rf,s)),240)*1.5;
    c=lerp(w,c,saturate(1-exp(-t*.0085))*.9);
  }
  c=c*(2.51*c+.03)/(c*(2.43*c+.59)+.14);
  return c;
}
)"},
{"scene:contour", "Contour Lines", R"(// Slow topographic map, minimal and dark
float3 scene(float2 uv,float2 p){
  float2 q=p*1.7+float2(uTime*.008,0);
  float n=fbm(q+.35*float2(noise(q*1.6+uTime*.03),noise(q*1.6-uTime*.025+9)));
  n+=.14*exp(-dot(p-(uMouse-.5)*uRes/min(uRes.x,uRes.y),p-(uMouse-.5)*uRes/min(uRes.x,uRes.y))*14);
  float v=n*17, w=max(fwidth(v),.0001);
  float ln=smoothstep(w*1.35,0,abs(frac(v-.5)-.5));
  float major=smoothstep(w*2.1,0,abs(frac(v/5-.5)-.5)*5);
  float3 bg=lerp(float3(.027,.033,.043),float3(.06,.078,.094),saturate(n*1.35-.15));
  float3 hi=lerp(float3(.18,.42,.45),float3(1,.5,.28),smoothstep(.42,.72,n));
  float3 c=bg*1.25+ln*hi*.42+major*hi*.9;
  return c*(1-.4*dot(p,p));
}
)"},
};