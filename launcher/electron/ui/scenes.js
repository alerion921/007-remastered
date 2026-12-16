// Original postcard illustrations for the library buttons. No network or game files needed.
function scene(id) {
    const alpine = id === 'nightfire', city = id === 'auf', strait = id === 'frwl';
    const [top, mid, bottom, sun, far, near, ink] = id === 'rogueagent'
        ? ['#140e14','#c76a1b','#ffdf7c','#fff6bb','#95602a','#482a28','#170f17']
        : alpine
        ? ['#10234d','#4887bf','#c5f1fa','#f3fcff','#5481a6','#1b385e','#0a162d']
        : city ? ['#351629','#bd4640','#ffc773','#fff3b7','#aa4a37','#592336','#1e1327']
        : strait ? ['#1b1036','#7b3a6b','#f2a65e','#ffe2a8','#6a3a5c','#2c1b38','#120a1c']
        : ['#07293b','#128d93','#fdcf8c','#fffbd1','#429899','#156570','#072938'];
    let seed = 917;
    const rand = () => (seed = seed * 16807 % 2147483647) / 2147483647;
    const many = (n, make) => Array.from({length: n}, (_, i) => make(i)).join('');
    const path = (d, fill, opacity = 1) => `<path d="${d}" fill="${fill}" opacity="${opacity}"/>`;
    const rect = (x,y,w,h,color,a=1) => `<rect x="${x}" y="${y}" width="${w}" height="${h}" fill="${color}" opacity="${a}"/>`;
    const x = alpine ? 152 : city ? 294 : strait ? 330 : 147, y = alpine ? 79 : city ? 136 : strait ? 150 : 128;
    let art = `<defs>
        <linearGradient id="sky-${id}" x2="0" y2="1">
          <stop stop-color="${top}"/><stop offset=".52" stop-color="${mid}"/><stop offset="1" stop-color="${bottom}"/>
        </linearGradient>
        <radialGradient id="halo-${id}"><stop stop-color="${sun}" stop-opacity=".68"/><stop offset="1" stop-color="${sun}" stop-opacity="0"/></radialGradient>
      </defs>
      <rect width="480" height="270" fill="url(#sky-${id})"/>
      ${rect(0,270,480,110,near)}
      <circle cx="${x}" cy="${y}" r="145" fill="url(#halo-${id})"/>
      <circle cx="${x}" cy="${y}" r="${alpine ? 33 : 63}" fill="${sun}"/>`;
    art += many(110, () => rect(rand()*480,rand()*105,1.4,1.4,sun,rand()*.73));
    art += many(18, () => path(`M${rand()*470-90} ${75+rand()*90}l${rand()*160+40} -4 -62 6z`,bottom,.34));
    if (alpine) {
        art += path('M0 168L64 93 99 132 114 128 153 177 210 129 261 168 383 75 406 104 418 99 480 149V310H0',far);
        art += path('M0 168L64 93 40 144 47 130 24 161ZM99 132L114 128 153 177 122 154 119 165ZM261 168L383 75 327 159 345 117 280 182Z',bottom);
        art += path('M0 98L49 137 82 139 168 222 251 171 278 181 347 150 370 162 480 105V330H0',near);
        art += path('M0 98L49 137 82 139 168 222 67 157 87 180ZM168 222L251 171 223 203 247 196 205 225Z',mid);
        // Fort on the skyline and a gondola crossing the valley.
        const tower = (a,b,w) => rect(a,b,w,197-b,ink) +
            path(`M${a-3} ${b}l${w/2+3} ${-w*1.65} ${w/2+3} ${w*1.65}z`,ink) +
            many(6,i => rect(a+4+(i%2)*(w-9),b+5+10*Math.floor(i/2),2,5,'#ffd58a',rand()));
        art += rect(275,137,73,55,ink) + tower(263,128,16) + tower(286,104,19) + tower(322,115,14) + tower(343,136,13);
        art += path('M0 225L115 241 191 219 249 181 318 164 361 176 406 146 480 150V380H0',ink);
        art += `<path d="M-5 89Q97 163 263 169 M-5 94Q97 168 263 174" stroke="${ink}" stroke-width="2" fill="none"/>`;
        art += path('M95 144h18v4h-8v15h13l6 8v20l-6 6H88l-6-6v-20l6-8h13v-15h-6Z',ink);
        art += rect(86,171,15,12,mid)+rect(105,171,15,12,mid);
        art += many(88,i => path(`M${i*6-20} ${224+31*Math.sin(i/17)-rand()*60}l-9 36h5l-10 34h7l-16 50h46l-16-50h7l-10-34h5z`,ink));
    } else if (city) {
        const skyline = (count, color, max) => many(count, i => {
            const a = Math.round(i*480/count), b = Math.round(232-rand()*max);
            const w = Math.ceil(480/count)+1;
            return rect(a,b,w,260-b,color) + rect(a+6,b-6,w/2,7,color) +
                many(Math.floor((237-b)/6), k => rect(a+2+Math.floor(rand()*(w-7)),b+6*k+2,4,2,sun,rand()*.68));
        });
        art += skyline(38,far,85) + skyline(24,near,72);
        art += path('M112 255V119L135 62V27H137V63L154 119V255ZM185 252V88H193V79H199V57H201V79H206V88H214V252Z',ink);
        art += path('M115 119L134 70V203ZM140 83L151 120V184Z',mid);
        art += path('M337 255V175L374 90V253ZM383 254V111L403 96 426 111V256Z',near);
        art += many(19,i=>rect(189,95+6*i,21,2,sun,rand()*.7)+rect(387,119+6*i,35,1,sun,rand()*.5));
        art += skyline(30,ink,47) + rect(0,255,480,125,near);
        art += many(230,()=>rect(rand()*480,255+rand()*91,rand()*24,1.8,bottom,rand()*.48));
        art += path('M72 274H164L155 281H81ZM116 271V222L150 271ZM112 270V231L89 270Z',ink);
    } else if (id === 'rogueagent') {
        // Desert ridge and a gold-lit skyline before the player's disc is selected.
        art += path('M0 150L72 96L140 146L190 124L310 155L391 137L480 84V380H0',far);
        art += many(22, i => {
            const x = i * 23, y = 162 + Math.floor(rand() * 92);
            return rect(x,y,24,380-y,near) + rect(x+4,y+5,2,210,sun,.45);
        });
        art += path('M0 253H150L233 132L313 253H480V380H0',ink);
        art += path('M233 132L313 253H262Z',far);
    } else if (strait) {
        // A city of domes and minarets over a strait at dusk, a night train crossing the bridge in front.
        art += path('M0 190L60 176 130 184 210 168 300 180 380 170 480 182V270H0',far);
        const dome = (cx, base, r) => path(`M${cx-r} ${base}A${r} ${r*0.95} 0 0 1 ${cx+r} ${base}Z`,ink) + rect(cx-1,base-r*0.95-9,2,10,ink);
        const minaret = (mx, top) => rect(mx-3,top,6,200-top,ink) + path(`M${mx-3} ${top}L${mx} ${top-16} ${mx+3} ${top}Z`,ink) + rect(mx-5,top+18,10,3,ink);
        art += rect(150,168,140,32,ink) + dome(220,168,36) + dome(178,178,16) + dome(262,178,16) + dome(200,184,10) + dome(240,184,10);
        art += minaret(132,96) + minaret(308,96) + minaret(150,118) + minaret(290,118);
        art += rect(20,180,90,20,ink) + dome(64,180,22) + minaret(104,128) + rect(380,176,80,24,ink) + dome(420,176,26) + minaret(372,120);
        art += many(26,i=>rect(20+rand()*440,184+rand()*12,2,3,'#ffd58a',rand()*.9));
        art += rect(0,200,480,80,mid,.55) + rect(0,200,480,80,near,.6);
        art += many(160,()=>rect(rand()*480,203+rand()*70,rand()*30,1.5,bottom,rand()*.45));
        art += rect(x-40,204,80,2,sun,.6) + rect(x-26,212,52,2,sun,.45) + rect(x-14,221,28,2,sun,.3);
        // the bridge and the train
        art += rect(0,262,480,10,ink) + many(13,i=>rect(i*40,262,6,120,ink)) + many(12,i=>path(`M${i*40+6} 272L${i*40+20} 300 ${i*40+34} 272Z`,ink,.9));
        art += many(6,i=>rect(70+i*58,236,54,26,ink)+many(4,k=>rect(76+i*58+k*12,242,8,7,'#ffd58a',.85)));
        art += path('M418 262V230H440L452 238H462L468 262Z',ink) + rect(446,214,8,16,ink);
        art += many(5,i=>`<circle cx="${452+i*7}" cy="${208-i*11}" r="${4+i*2}" fill="${bottom}" opacity="${.3-i*.05}"/>`);
        art += many(4,i=>path(`M${70+i*37} ${70+rand()*40}q5 -2 9 2 4 -5 10 -5 -5 1 -10 8 -3 -4 -9 -5`,ink));
        art += rect(0,272,480,110,ink);
    } else {
        art += path('M0 142L44 154 121 210 189 193 246 211 337 178 372 132 411 115 444 126 480 92V312H0',far);
        art += path('M0 198L76 225 198 237 246 215 322 223 391 168 480 139V310H0',near);
        art += rect(0,229,480,150,mid);
        art += many(140,()=>rect(rand()*480,229+rand()*86,rand()*51,2,bottom,rand()*.5));
        // Suspension bridge and coastal hills.
        art += path('M0 175L480 198V203L0 184Z',ink);
        for (const [a,b,w] of [[78,97,8],[298,59,12],[438,133,6]]) {
            art += rect(a,b,w,248-b,ink)+rect(a+2*w,b,w,248-b,ink);
            for (let j=b+10;j<243;j+=26) art += rect(a,j,3*w,6,ink);
        }
        art += `<path d="M0 154Q54 151 82 105Q208 251 304 69Q370 236 442 140L495 186" fill="none" stroke="${ink}" stroke-width="4"/>`;
        art += many(17,i=>rect(86+13*i,112+15.2*i-1.05*i*i,1,Math.max(1,69-14.6*i+1.05*i*i),ink));
        art += path('M0 211L42 227 67 266 125 289 219 301 314 273 343 224 407 207 455 175 480 160V380H0',ink);
        art += many(6,i=>path(`M${163+i*17} ${68+rand()*40}q5 -2 9 2 4 -5 10 -5 -5 1 -10 8 -3 -4 -9 -5`,ink));
    }
    return `<svg viewBox="0 0 480 380" class="art" preserveAspectRatio="xMidYMid slice" aria-hidden="true">${art}</svg>`;
}
