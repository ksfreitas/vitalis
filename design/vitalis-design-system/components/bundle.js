/* @ds-bundle: {"format":4,"namespace":"Vitalis","components":[]} */
(function(){
var NETID=0;

function px(x,y,w,h,f){return '<rect x="'+x+'" y="'+y+'" width="'+w+'" height="'+h+'" fill="'+f+'"/>'}
var DIG={"0":"111101101101111","1":"010110010010111","2":"111001111100111","3":"111001111001111","4":"101101111001001","5":"111100111001111","6":"111100111101111","7":"111001001001001","8":"111101111101111","9":"111101111001111"};
function digits(s,x0,y0,k,f){var o='',x=x0;for(var i=0;i<s.length;i++){var d=DIG[s[i]];for(var j=0;j<15;j++){if(d[j]==='1')o+=px(x+(j%3)*k,y0+Math.floor(j/3)*k,k,k,f)}x+=3*k+(k===2?1:1)}return o}
function stateColor(v,inv,on){if(!on)return 'var(--tray-ink)';var w=inv?100-v:v;return w>=90?'var(--status-crit)':(w>=70?'var(--status-warn)':'var(--tray-ink)')}
function meter(style,v,o){o=o||{};v=Math.max(0,Math.min(100,Math.round(v)));var f=stateColor(v,o.inv,o.alert!==false),t='var(--tray-track)',k='',h=o.hist||[];
 if(style==='number'){var s=String(v);if(s.length<=2){var w=s.length*6+(s.length-1);k+=digits(s,Math.floor((16-w)/2),1,2,f)}else{k+=digits(s,2,3,1,f)}
  k+=px(1,13,14,2,t)+px(1,13,Math.round(14*v/100),2,f)}
 else if(style==='bar'){k+='<rect x="4.5" y="1.5" width="7" height="13" fill="none" stroke="var(--tray-ink)"/>';var n=Math.round(10*v/100);k+=px(6,13-n,4,n,f)}
 else if(style==='ring'){k+='<circle cx="8" cy="8" r="6" fill="none" stroke="'+t+'" stroke-width="2"/><circle cx="8" cy="8" r="6" fill="none" stroke="'+f+'" stroke-width="2" pathLength="100" stroke-dasharray="'+v+' 100" transform="rotate(-90 8 8)"/>'}
 else if(style==='columns'){var a=h.length?h.slice(-5):[v*.5,v*.7,v*.4,v*.9,v];while(a.length<5)a.unshift(0);for(var i=0;i<5;i++){var hh=Math.max(1,Math.round(14*a[i]/100));k+=px(1+i*3,15-hh,2,hh,i===4?f:'var(--tray-ink)')}}
 return k}
function svgMeter(style,v,size,o){return '<svg width="'+size+'" height="'+size+'" viewBox="0 0 16 16" shape-rendering="crispEdges" role="img" aria-label="'+style+' '+v+'%">'+meter(style,v,o)+'</svg>'}


var LET={C:"111100100100111",P:"111101111100100",U:"101101101101111",G:"111100101101111",M:"101111111101101",E:"111100111100111",S:"111100111001111",D:"110101101101110",T:"111010010010010",K:"101101110101101",B:"110101110101110",A:"010101111101101",0:"111101101101111",1:"010110010010111",2:"111001111100111",3:"111001111001111"};
var ARW={down:"0110001100111111111000100",up:"0010001110111110110001100"};
var BIG={"0":[".##.","#..#","#..#","#..#","#..#","#..#","#..#","#..#",".##."],"1":["..#.",".##.","..#.","..#.","..#.","..#.","..#.","..#.",".###"],"2":[".##.","#..#","...#","...#","..#.",".#..","#...","#...","####"],"3":[".##.","#..#","...#","...#",".##.","...#","...#","#..#",".##."],"4":["...#","..##",".#.#","#..#","#..#","####","...#","...#","...#"],"5":["####","#...","#...","###.","...#","...#","...#","#..#",".##."],"6":[".##.","#...","#...","###.","#..#","#..#","#..#","#..#",".##."],"7":["####","...#","...#","..#.","..#.",".#..",".#..",".#..",".#.."],"8":[".##.","#..#","#..#","#..#",".##.","#..#","#..#","#..#",".##."],"9":[".##.","#..#","#..#","#..#",".###","...#","...#","#..#",".##."]};
var LABEL={cpu:'CPU',gpu:'GPU',memory:'MEM',disk:'SSD',temp:'TMP',battery:'BAT'};
DIG.K="101101110101101";DIG.M="101111111101101";DIG.G="111100101101111";
var AR5={down:["00100","00100","11111","01110","00100"],up:["00100","01110","11111","00100","00100"]};
var B7={"0":".##.#..##..##..##..##..#.##.","1":"..#..##...#...#...#...#..###","2":".##.#..#...#..#..#..#...####","3":"###....#...#.##....#...####.","4":"#..##..##..#####...#...#...#","5":"#####...###....#...##..#.##.","6":".##.#...###.#..##..##..#.##.","7":"####...#..#...#..#...#...#..","8":".##.#..##..#.##.#..##..#.##.","9":".##.#..##..#.###...#...#.##.","K":"#..##.#.##..##..#.#.#..##..#","M":"#..##########..##..##..##..#","G":".##.#..##...#.###..##..#.##."};
function digits7(s,y0,f){var n=s.length,gap=n>2?1:2,w=n*4+(n-1)*gap,x=Math.floor((16-w)/2),o='';for(var i=0;i<n;i++){var g=B7[s[i]];if(!g)continue;for(var j=0;j<28;j++)if(g[j]==='#')o+=px(x+i*(4+gap)+(j%4),y0+Math.floor(j/4),1,1,f)}return o}
LET.N="110101101101101";LET.H="101101111101101";LET.R="110101110101101";LET.V="101101101101010";LET.O="111101101101111";LET.L="100100100100111";LET.F="111100110100100";LET.I="111010010010111";LET.X="101101010101101";LET.Y="101101010010010";LET.Z="111001010100111";LET.W="101101111111101";LET.J="001001001101111";LET.Q="111101101111001";LET.U="101101101101111";LET.P="111101111100100";LET.D="110101101101110";
function labelPx(id,o,y0,f){var net=(id==='down'||id==='up'),t=net?(id==='down'?'DN':'UP'):((o.lab||LABEL[id])+(o.idx!=null?o.idx:'')).toUpperCase().slice(0,4),o2='',w,x,ox=net?6:0;
 w=ox+t.length*4-1;x=Math.floor((16-w)/2);
 if(net){var a=AR5[id];for(var r=0;r<5;r++)for(var c=0;c<5;c++)if(a[r][c]==='1')o2+=px(x+c,y0+r,1,1,f)}
 for(var i=0;i<t.length;i++){var d=LET[t[i]]||DIG[t[i]]||'000000000000000';for(var j=0;j<15;j++)if(d[j]==='1')o2+=px(x+ox+i*4+(j%3),y0+Math.floor(j/3),1,1,f)}return o2}
function bigDigits(s,y0,f){var n=s.length,gap=n>2?1:2,w=n*4+(n-1)*gap,x=Math.floor((16-w)/2),o='';for(var i=0;i<n;i++){var g=BIG[s[i]];if(!g)continue;for(var r=0;r<9;r++)for(var c=0;c<4;c++)if(g[r][c]==='#')o+=px(x+i*(4+gap)+c,y0+r,1,1,f)}return o}
function ident(id,txt,pct,mode,o){o=o||{};var f=pct==null?'var(--tray-ink)':stateColor(pct,o.inv,o.alert!==false),t='var(--tray-track)',k=labelPx(id,o,1,'var(--tray-ink)'),NET=(id==='down'||id==='up'),s=String(txt);
 if(NET)s=s+(o.unit||'K');
 if(mode==='bar'){var by=8,bh2=7;k+=px(1,by,14,bh2,t)+px(1,by,Math.round(14*(pct||0)/100),bh2,f)}
 else if(mode==='spark'){var a=(o.hist||[]).slice(-5);while(a.length<5)a.unshift(0);for(var i=0;i<5;i++){var hh=Math.max(1,Math.round(8*a[i]/100));k+=px(1+i*3,15-hh,2,hh,i===4?f:'var(--tray-ink)')}}
 else{k+=NET?(s.length>3?digits(s,0,9,1,f):digits7(s,8,f)):bigDigits(s,7,f)}
 return k}
function svgIdent(id,txt,pct,mode,size,o){return '<svg width="'+size+'" height="'+size+'" viewBox="0 0 16 16" shape-rendering="crispEdges" role="img" aria-label="'+id+' '+txt+((o&&o.unit)||'')+'">'+ident(id,txt,pct,mode,o)+'</svg>'}
var G16={"cpu": "<rect x=\"3.5\" y=\"3.5\" width=\"9\" height=\"9\" fill=\"none\" stroke=\"var(--tray-ink)\"/><rect x=\"6\" y=\"6\" width=\"4\" height=\"4\" fill=\"var(--tray-ink)\"/><path d=\"M6.5 1v2M9.5 1v2M6.5 13v2M9.5 13v2M1 6.5h2M1 9.5h2M13 6.5h2M13 9.5h2\" fill=\"none\" stroke=\"var(--tray-ink)\"/>", "gpu": "<rect x=\"1.5\" y=\"3.5\" width=\"13\" height=\"9\" fill=\"none\" stroke=\"var(--tray-ink)\"/><circle cx=\"8\" cy=\"8\" r=\"2.5\" fill=\"none\" stroke=\"var(--tray-ink)\"/><rect x=\"11\" y=\"5\" width=\"2\" height=\"1\" fill=\"var(--tray-ink)\"/>", "memory": "<rect x=\"1.5\" y=\"3.5\" width=\"13\" height=\"7\" fill=\"none\" stroke=\"var(--tray-ink)\"/><rect x=\"3\" y=\"5\" width=\"2\" height=\"3\" fill=\"var(--tray-ink)\"/><rect x=\"7\" y=\"5\" width=\"2\" height=\"3\" fill=\"var(--tray-ink)\"/><rect x=\"11\" y=\"5\" width=\"2\" height=\"3\" fill=\"var(--tray-ink)\"/><path d=\"M3.5 10.5v3M6.5 10.5v3M9.5 10.5v3M12.5 10.5v3\" fill=\"none\" stroke=\"var(--tray-ink)\"/>", "disk": "<rect x=\"1.5\" y=\"4.5\" width=\"13\" height=\"7\" fill=\"none\" stroke=\"var(--tray-ink)\"/><path d=\"M3.5 8.5h5\" fill=\"none\" stroke=\"var(--tray-ink)\"/><rect x=\"11\" y=\"8\" width=\"2\" height=\"1\" fill=\"var(--tray-ink)\"/>", "sensors": "<path d=\"M6.5 8.6V3a1.5 1.5 0 0 1 3 0v5.6a3.5 3.5 0 1 1-3 0z\" fill=\"none\" stroke=\"var(--tray-ink)\"/><circle cx=\"8\" cy=\"11.5\" r=\"1.5\" fill=\"var(--tray-ink)\"/><path d=\"M8 5v6\" fill=\"none\" stroke=\"var(--tray-ink)\"/>", "down": "<path d=\"M8 2.5v10M4.5 9l3.5 3.5L11.5 9\" fill=\"none\" stroke=\"var(--tray-ink)\"/>", "up": "<path d=\"M8 13.5v-10M4.5 7L8 3.5 11.5 7\" fill=\"none\" stroke=\"var(--tray-ink)\"/>"};

var HDL={cpu:'CPU',gpu:'GPU',memory:'MEM',disk:'SSD',temp:'TMP',battery:'BAT'};
var TRAYF='"Segoe UI Variable Text","Segoe UI",system-ui,-apple-system,"SF Pro Text",sans-serif';
function identHD(id,txt,pct,S,o){o=o||{};var f=pct==null?'var(--tray-ink)':stateColor(pct,o.inv,o.alert!==false),s=String(txt),
 lf=Math.max(6,Math.round(S*0.34)),lb=Math.round(S*0.36),nf=Math.round(S*((id==='down'||id==='up')?((String(txt)+(o.unit||'K')).length>3?0.50:0.58):(s.length>2?0.56:0.64))),nb=S-Math.round(S*0.06),k='',
 LF="font-family='"+TRAYF+"' font-weight='600'",NF="font-family='"+TRAYF+"' font-weight='400'";
 if(id==='down'||id==='up'){var ah=Math.round(S*0.30),aw=Math.round(S*0.26),gap=Math.max(1,Math.round(S*0.05)),tx=id==='down'?'DN':'UP',tw=Math.round(lf*0.62*2),tot=aw+gap+tw,ax=Math.round((S-tot)/2),ay=lb-ah,
   st=Math.max(1,aw*0.18),sx=ax+(aw-st)/2,hy=ah*0.60,d;
  if(id==='down')d='M'+sx+' '+ay+'H'+(sx+st)+'V'+(ay+ah-hy)+'H'+(ax+aw)+'L'+(ax+aw/2)+' '+(ay+ah)+'L'+ax+' '+(ay+ah-hy)+'H'+sx+'Z';
  else d='M'+(ax+aw/2)+' '+ay+'L'+(ax+aw)+' '+(ay+hy)+'H'+(sx+st)+'V'+(ay+ah)+'H'+sx+'V'+(ay+hy)+'H'+ax+'Z';
  k+='<path d="'+d+'" fill="var(--tray-ink)"/><text x="'+(ax+aw+gap)+'" y="'+lb+'" '+LF+' font-size="'+lf+'" fill="var(--tray-ink)">'+tx+'</text>';s=s+(o.unit||'K')}
 else k+='<text x="'+(S/2)+'" y="'+lb+'" text-anchor="middle" '+LF+' font-size="'+lf+'" letter-spacing="'+(S/80).toFixed(2)+'" fill="var(--tray-ink)">'+(o.lab||HDL[id])+(o.idx!=null?o.idx:'')+'</text>';
 var bx2=Math.round(S*0.06),top=Math.round(S*0.48),hh=S-top-Math.round(S*0.04);
 if(o.mode==='bar'){k+='<rect x="'+bx2+'" y="'+top+'" width="'+(S-2*bx2)+'" height="'+hh+'" rx="'+(S/24).toFixed(1)+'" fill="var(--tray-track)"/><rect x="'+bx2+'" y="'+top+'" width="'+Math.round((S-2*bx2)*(pct||0)/100)+'" height="'+hh+'" rx="'+(S/24).toFixed(1)+'" fill="'+f+'"/>';return k}
 if(o.mode==='spark'){var a2=(o.hist||[]).slice(-5);while(a2.length<5)a2.unshift(0);var cw=(S-2*bx2)/5;for(var i=0;i<5;i++){var ch=Math.max(1,Math.round(hh*a2[i]/100));k+='<rect x="'+(bx2+i*cw+cw*0.15).toFixed(1)+'" y="'+(top+hh-ch)+'" width="'+(cw*0.7).toFixed(1)+'" height="'+ch+'" rx="'+(S/48).toFixed(1)+'" fill="'+(i===4?f:'var(--tray-ink)')+'"/>'}return k}
 k+='<text x="'+(S/2)+'" y="'+nb+'" text-anchor="middle" '+NF+' font-size="'+nf+'" fill="'+f+'" style="font-variant-numeric:tabular-nums;font-feature-settings:\'tnum\' 1"'+(s.length>2?' textLength="'+(S-1)+'" lengthAdjust="spacingAndGlyphs"':'')+'>'+s+'</text>';
 return k}
function devRatio(){return (typeof window!=='undefined'&&window.devicePixelRatio)||1}
function svgIcon(id,txt,pct,S,o){o=o||{};var D=Math.round(S*devRatio());if(o.pixel)return svgIdent(id,txt,pct,o.mode||'num',S,o);return '<svg width="'+S+'" height="'+S+'" viewBox="0 0 '+D+' '+D+'" role="img" aria-label="'+id+' '+txt+(o.unit||'')+'">'+identHD(id,txt,pct,D,o)+'</svg>'}

function macHist(seed,v){var s=seed*131+7,a=[];for(var i=0;i<14;i++){s=(s*9301+49297)%233280;a.push(Math.max(4,Math.min(100,v+(s/233280-.5)*50)))}a[13]=v;return a}
function macGlyph(g){return '<svg width="16" height="16" viewBox="0 0 16 16"><use href="#i-'+g+'"/></svg>'}
function macItem(m){var v=m.v,f=stateColor(v,m.inv,!m.net),h=macHist(m.lab.length+(m.seed||0),v),st='<span class="st"><small>'+m.lab+'</small><b>'+m.t+'</b></span>',s=m.mac;
 if(s==='glyph')return '<span class="it">'+macGlyph(m.g)+'<span>'+m.t+'</span></span>';
 if(s==='text')return '<span class="it">'+st+'</span>';
 if(s==='ring')return '<span class="it">'+svgMeter('ring',v,16,{inv:m.inv})+'<span>'+m.t+'</span></span>';
 if(s==='graph'){var d='M0 16';h.forEach(function(x,i){d+=' L'+(i*32/13).toFixed(1)+' '+(16-x*.15).toFixed(1)});
  return '<span class="it">'+st+'<svg width="32" height="16" viewBox="0 0 32 16"><rect width="32" height="16" rx="2" fill="var(--tray-track)" opacity=".45"/><path d="'+d+' L32 16Z" fill="'+f+'"/></svg></span>'}
 if(s==='columns'){var c='';h.slice(-10).forEach(function(x,i){var hh=Math.max(1,Math.round(x*.15));c+='<rect x="'+(i*3)+'" y="'+(16-hh)+'" width="2" height="'+hh+'" fill="'+(i===9?f:'var(--tray-ink)')+'"/>'});
  return '<span class="it">'+st+'<svg width="29" height="16" viewBox="0 0 29 16" shape-rendering="crispEdges">'+c+'</svg></span>'}
 if(s==='bars'){function mb(x,col){var hh=Math.max(2,Math.round(14*x/100));return '<rect x="0" y="1" width="3" height="14" rx="1.5" fill="var(--tray-track)" opacity=".55"/><rect x="0" y="'+(15-hh)+'" width="3" height="'+hh+'" rx="1.5" fill="'+col+'"/>'}
  return '<span class="it">'+st+'<svg width="8" height="16" viewBox="0 0 8 16">'+mb(v,f)+'<g transform="translate(5 0)">'+mb(Math.round(v*.6),'var(--tray-ink)')+'</g></svg></span>'}
 if(s==='io'){var r=macHist(7,m.r||40),w=macHist(11,m.w||15),c='';for(var i=0;i<12;i++){var hr=Math.max(1,Math.round(r[i+2]*.07)),hw=Math.max(1,Math.round(w[i+2]*.07));c+='<rect x="'+(i*3)+'" y="'+(8-hr)+'" width="2" height="'+hr+'" rx=".5" fill="var(--series-e)"/><rect x="'+(i*3)+'" y="9" width="2" height="'+hw+'" rx=".5" fill="var(--series-b)"/>'}
  return '<span class="it"><span class="st"><small>'+m.lab+'</small><b>'+(m.io||m.t)+'</b></span><svg width="35" height="16" viewBox="0 0 35 16">'+c+'</svg></span>'}
 return '<span class="it">'+st+'</span>'}
var MAC_OPTS=[['graph','Rótulo + gráfico'],['io','Rótulo + leitura/gravação'],['columns','Rótulo + colunas'],['bars','Rótulo + barras'],['ring','Anel + valor'],['glyph','Glifo + valor'],['text','Só texto']];

window.Vitalis={meter:meter,svgMeter:svgMeter,ident:ident,svgIdent:svgIdent,identHD:identHD,svgIcon:svgIcon,macItem:macItem,stateColor:stateColor};
})();
