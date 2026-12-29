const consoleUI=/*CONSOLE*/null;
const words=consoleUI[zh?'zh_CN':'en'];
const ip='100.84.12.7', url=`http://${ip}/`;
const account='demo@example.org', network='demo-tailnet';
const common=[
  ['overview','打开配置','Open Config','点击 MiniHub 左侧栏的「配置」。','Select Config in the MiniHub sidebar.'],
  ['config','找到 Tailscale','Find Tailscale','选择网络下方的 Tailscale 卡片。','Select the Tailscale card below Network.'],
  ['enable','启用 Tailscale','Enable Tailscale','先勾选「启用 Tailscale」，再配置主机名和登录方式。','Check Enable Tailscale before configuring the hostname or login method.'],
  ['host','设置主机名','Choose a hostname','输入设备名称，点击「应用」。','Enter the device name and select Apply.'],
  ['method','选择登录方式','Choose a sign-in method','点击「交互登录」扫码，或展开「可选 auth key」。','Select Interactive login to scan, or expand Optional auth key.']
];
const scan=[
  ['qr','扫描登录二维码','Scan the login QR code','点击手机打开相机。','Tap the phone to open the camera.'],
  ['camera','用手机扫码','Scan with your phone','点击识别出的黄色链接。','Tap the detected yellow link.'],
  ['connect','授权 MiniHub','Authorize MiniHub','核对设备和网络，点击 Connect。','Verify the device and network, then tap Connect.'],
  ['success','MiniHub 已加入 Tailscale','MiniHub joined Tailscale','这一步仅完成设备授权，尚未登录 MiniHub 控制台。点击 close this 返回桌面。','Only device authorization is complete. Tap close this to return home before signing in to MiniHub.']
];
const key=[
  ['key','填写注册密钥','Enter the auth key','点击密钥框填入模拟密钥，请勿输入真实密钥。','Tap the key field to insert a mock key. Never enter a real key.'],
  ['apply','应用配置','Apply settings','点击「应用」启动隧道。','Select Apply to start the tunnel.'],
  ['connected','Hub 已连接','Hub connected','点击手机查看已授权的设备。','Tap the phone to check the authorized device.']
];
const remote=[
  ['appHome','打开 Tailscale','Open Tailscale','点击桌面上的 Tailscale 图标。','Tap Tailscale on the home screen.'],
  ['peers','核对 Hub 地址','Check the Hub address',`手机连接同一 Tailscale 网络后，可通过 ${url} 远程访问 MiniHub。点击高亮地址返回桌面。`,`Use ${url} to access MiniHub remotely on the same tailnet. Tap the highlighted address to return home.`],
  ['webHome','打开浏览器','Open the browser','点击桌面上方的紫色星球图标。','Tap the purple planet at the top of the home screen.'],
  ['address','输入远程地址','Enter the remote address',`输入 ${url} 或点击建议地址。`,`Enter ${url} or tap the suggestion.`],
  ['password','登录控制台','Sign in to MiniHub','点击密码框，模拟填入 Hub 本地密码。','Tap Password to simulate entering the Hub’s local password.'],
  ['submit','提交登录','Submit login','点击 Submit 登录 MiniHub。','Tap Submit to sign in to MiniHub.'],
  ['done','登录成功','Signed in','已通过 Tailscale 打开 MiniHub 概览。','MiniHub overview is open over Tailscale.']
];
let route, index, host, page;
const mobile=$('#phone'), stage=$('#stage');
const doc=stage.contentDocument;
const hub=id=>doc.getElementById(id);
const ts=id=>hub('sys-ts-'+id);
function reset(){
  route=[...common,...scan,...remote];
  index=0;
  host='minihub';
  ts('host').setCustomValidity('');
  render();
}
function next(){
  if(index<route.length-1){index++;render()}
}
function frame(){
  const main=$('main'), box=$('article');
  main.style.setProperty('--peek-width',Math.min(130,Math.max(57,main.clientWidth*.16))+'px');
  const phoneWidth=Math.min(270,main.clientWidth*.71);
  main.style.setProperty('--size',phoneWidth+'px');
  mobile.style.setProperty('--scale',(phoneWidth-12)/360);
  mobile.style.height=(12+(phoneWidth-12)*780/360)+'px';
  const zoom=index>=2;
  const target=hub('sys-tailscale-card');
  if(!target)return;
  const bounds=target.getBoundingClientRect();
  const w=box.clientWidth,h=box.clientHeight-35;
  const width=zoom?bounds.width+32:stage.offsetWidth;
  // Reserve the QR panel's height throughout setup so expanding it doesn't zoom out.
  const height=zoom?Math.max(690,bounds.height+32):page==='config'?bounds.bottom+20:740;
  const scale=Math.min(w/width,h/height);
  const x=zoom?Math.min(0,(w-width*scale)/2-(bounds.left-16)*scale):0;
  const y=zoom?-(bounds.top-16)*scale:0;
  stage.style.transform=`translate(${x}px,${y}px) scale(${scale})`;
}
function initHub(){
  doc.open();
  doc.write(`<!doctype html><style>${consoleUI.css}
    html,body{overflow:hidden} .app{height:100%}
    body *{pointer-events:none!important}
    .target{pointer-events:auto!important;cursor:pointer!important;position:relative}
    .target:not(input):before,.point:before{content:'';position:absolute;inset:-6px;border:3px solid #ffbf47;border-radius:12px;pointer-events:none}
    .target:focus-visible:before,.point:has(:focus-visible):before{border-color:white}
    label.point{width:max-content;padding-right:42px}
    label.point:after{right:4px}
    .target:not(input):after,.point:after{content:'👈';position:absolute;top:50%;right:4px;transform:translateY(-50%);font-size:25px;pointer-events:none}
    .point{position:relative}
    .point:after{right:10%}
    .modal-actions .target:after,summary.target:after{right:-32px}
    .modal-actions .target{margin-right:32px}
    #sys-tailscale-card.target:after{top:24px}
    #sys-ts-key-details summary.target{width:max-content;padding-right:0}
    @keyframes guide-choice{from{opacity:1}to{opacity:.23}}
    @media(prefers-reduced-motion:no-preference){
      .choose-login .target:before,.choose-login .target:after{animation:guide-choice 1s ease-in-out infinite alternate}
      .choose-login summary.target:before,.choose-login summary.target:after{animation-delay:-1s}
    }
    .choose-login:has(.target:hover) .target:before,.choose-login:has(.target:hover) .target:after{animation:none;opacity:.23}
    .choose-login:has(.target:hover) .target:hover:before,.choose-login:has(.target:hover) .target:hover:after{opacity:1}
    .choose-login #sys-ts-key-details{position:relative;margin-top:18px;width:max-content}
    .choose-login #sys-ts-key-details:after{
      content:"${t('二选一','Choose one')}";
      position:absolute;left:calc(100% + 48px);top:50%;transform:translateY(-50%);
      padding:6px 13px 6px 19px;white-space:nowrap;font-size:14px;
      clip-path:polygon(0 50%,7px 30%,7px 0,100% 0,100% 100%,7px 100%,7px 70%);
      color:#392600;background:#ffda80;border-radius:14px 9px 9px 14px;font-weight:700;pointer-events:none
    }
    </style>${consoleUI.html}`);
  doc.close();
  for(const el of doc.querySelectorAll('[data-i18n]')){
    el.textContent=words[el.dataset.i18n]??el.textContent;
  }
  for(const el of doc.querySelectorAll('[data-i18n-ph]'))el.placeholder=words[el.dataset.i18nPh]||'';
  hub('lang-sel').textContent=zh?'EN':'中文';
  hub('user-ava').textContent='D';
  hub('user-name').textContent='Demo';
  for(const id of ['s-total','s-online','s-adapters'])hub(id).textContent='3';
  hub('content').innerHTML=devices();
  hub('sys-adapters-list').textContent='☑ Wi-Fi　 ☐ BLE Mesh　 ☐ Zigbee　 ☐ Thread';
  ts('login-url').value='https://login.tailscale.com/a/demo';
  ts('hub-url').value=url;
  ts('auth').readOnly=true;
  const card=hub('sys-tailscale-card');
  card.hidden=false;
  doc.addEventListener('click',e=>{
    if(page==='enable'&&e.target.matches('label[for="sys-ts-enabled"]'))return;
    const el=e.target.closest('.target');
    if(!el)return;
    if(page==='enable'){
      if(ts('enabled').checked)next();
      return;
    }
    e.preventDefault();
    if(page==='host'){
      const input=ts('host');
      if(!/^[a-z0-9](?:[a-z0-9-]*[a-z0-9])?$/.test(input.value)){
        input.setCustomValidity(t('请使用小写字母、数字，中间可用连字符。','Use lowercase letters or digits, with optional hyphens between them.'));
        input.reportValidity();input.oninput=()=>input.setCustomValidity('');return;
      }
      host=input.value;
    }
    if(el.matches('summary'))route=[...common,...key,...remote];
    next();
  });
  doc.onkeydown=e=>{
    if(e.key==='Enter'&&e.target===ts('host'))doc.querySelector('.target').click();
    else if(['Enter',' '].includes(e.key)&&e.target===card){e.preventDefault();card.click()}
  };
}
function showHub(){
  const home=page==='overview', online=['connected','success'].includes(page)||index>=route.length-remote.length;
  const card=hub('sys-tailscale-card'), config=doc.querySelector('[data-view=config]');
  hub('view-overview').hidden=!home;
  hub('view-config').hidden=home;
  hub('page-title').textContent=words[home?'title.overview':'title.config'];
  doc.querySelector('[data-view=overview]').classList.toggle('active',home);
  config.classList.toggle('active',!home);
  const [apply,login]=card.querySelectorAll(':scope > .modal-actions button');
  const summary=card.querySelector('summary');
  card.classList.toggle('choose-login',page==='method');
  const controls={overview:[config],config:[card],enable:[ts('enabled')],host:[apply],
    method:[login,summary],key:[ts('auth')],apply:[apply]};
  for(const el of doc.querySelectorAll('.target'))el.classList.remove('target');
  for(const el of doc.querySelectorAll('input,button,summary,select,[tabindex]'))el.tabIndex=-1;
  for(const el of controls[page]||[]){el.classList.add('target');el.tabIndex=0}
  ts('enabled').checked=index>2;
  ts('enabled').parentElement.classList.toggle('point',page==='enable');
  ts('auth').parentElement.classList.toggle('point',page==='key');
  ts('enabled').disabled=page!=='enable';
  ts('enabled').parentElement.style.setProperty('pointer-events',page==='enable'?'auto':'none','important');
  ts('host').value=host;
  ts('host').readOnly=page!=='host';
  ts('host').style.setProperty('pointer-events',page==='host'?'auto':'none','important');
  if(page==='host')ts('host').tabIndex=0;
  ts('key-details').open=['key','apply'].includes(page);
  ts('auth').value=page==='apply'?'demo-only-key':'';
  ts('login-wrap').hidden=!['qr','camera','connect'].includes(page);
  ts('hub-wrap').hidden=!online;
  ts('status-line').textContent=t('状态：','State: ')+(online?'connected · '+ip:index>=4?'needs_login':'disabled');
  ts('qr').innerHTML=qr();
  ts('hub-qr').innerHTML=qr(true);
  stage.classList.toggle('moving',index>=2);
  frame();
}
function devices(){
  return [t('客厅灯','Living room light'),t('卧室空调','Bedroom AC'),t('温度传感器','Temperature sensor')].map((name,i)=>
    `<div style="display:flex;justify-content:space-between;background:#161e31;padding:20px;border-radius:12px;margin:10px 0">${name}<b style="color:#43d5ac">${['● ON','24 °C','22 °C'][i]}</b></div>`).join('');
}
// Precomputed offline QR matrices: demo login URL and sample Hub URL.
const codes=[
  [
    "0000000000000000000000000000000000000",
    "0000000000000000000000000000000000000",
    "0000000000000000000000000000000000000",
    "0000000000000000000000000000000000000",
    "0000111111101101111100111011111110000",
    "0000100000101110010011101010000010000",
    "0000101110100001000010111010111010000",
    "0000101110101001101101110010111010000",
    "0000101110100010101010010010111010000",
    "0000100000100011110111111010000010000",
    "0000111111101010101010101011111110000",
    "0000000000001011000111001000000000000",
    "0000101101110001010111110010010110000",
    "0000111000011001011100111111100010000",
    "0000110011111000010010000110001100000",
    "0000011001000100100100100000100010000",
    "0000010110100100001001000100011000000",
    "0000010100011101101110010010001110000",
    "0000000111101110010001111101101110000",
    "0000010011001010001110010111100100000",
    "0000100011110011001100100101110100000",
    "0000011111001010101101001101011100000",
    "0000101010110010011110000001001000000",
    "0000000110001100011011100000101000000",
    "0000011000110011111011001111111000000",
    "0000000000001111000011101000111110000",
    "0000111111101000101000111010110100000",
    "0000100000101101011000101000110000000",
    "0000101110100111000101001111101100000",
    "0000101110101110110111011101110010000",
    "0000101110101101101000011001001010000",
    "0000100000100101001010001100110100000",
    "0000111111101011000100011100100100000",
    "0000000000000000000000000000000000000",
    "0000000000000000000000000000000000000",
    "0000000000000000000000000000000000000",
    "0000000000000000000000000000000000000"
  ],
  [
    "000000000000000000000000000000000",
    "000000000000000000000000000000000",
    "000000000000000000000000000000000",
    "000000000000000000000000000000000",
    "000011111110111101001011111110000",
    "000010000010000111100010000010000",
    "000010111010100111000010111010000",
    "000010111010011001010010111010000",
    "000010111010001010101010111010000",
    "000010000010111111100010000010000",
    "000011111110101010101011111110000",
    "000000000000010010110000000000000",
    "000010100011001001110001001010000",
    "000010111000100011010110010110000",
    "000010010111010110010111111010000",
    "000011001100010111000000010000000",
    "000010010011000011010110000010000",
    "000000000101001010010010000110000",
    "000011011110001011111000111010000",
    "000000101101110110111010000000000",
    "000011011110000001101111100100000",
    "000000000000101001101000101010000",
    "000011111110100100001010110010000",
    "000010000010000001001000100110000",
    "000010111010001111011111110110000",
    "000010111010010010000001111100000",
    "000010111010101011101001100110000",
    "000010000010000110111011100000000",
    "000011111110110001111110010010000",
    "000000000000000000000000000000000",
    "000000000000000000000000000000000",
    "000000000000000000000000000000000",
    "000000000000000000000000000000000"
  ]
];
function qr(remote=false){
  const rows=codes[Number(remote)],size=rows.length;
  const path=rows.map((row,y)=>Array.from(row,(bit,x)=>bit==='1'?`M${x} ${y}h1v1h-1z`:'').join('')).join('');
  return `<svg width="148" height="148" viewBox="0 0 ${size} ${size}" shape-rendering="crispEdges" role="img" aria-label="Demo QR"><rect width="100%" height="100%" fill="white"/><path fill="black" d="${path}"/></svg>`;
}
const dots='<span class="mark">'+('<i></i>'.repeat(9))+'</span>';
function desktop(){
  const icon=(symbol,name,color)=>`<div><b style="background:${color}">${symbol}</b>${name}</div>`;
  const app=page==='appHome', web=page==='webHome';
  return `<div class="clock">15:47<small>Mon, Dec 28</small></div><div class="weather">Cloudy 10° ☁</div>
    <div class="apps"><button ${app?'id="next"':'disabled'}><b>${dots}</b>Tailscale</button>
    <button ${web?'id="next"':'disabled'}><b style="background:#eee"><i class="planet"></i></b>${t('浏览器','Browser')}</button></div>
    <div class="pages">· ● · · ·</div><div class="dock">${icon('☎','','#11c77c')}${icon('▢','','#269df8')}
    ${icon('♫','','#fb346c')}${icon('◉','','#6470a5')}</div>`;
}
// Serialized into the opaque sandbox: no firmware boot, storage or network.
function mountOverview(strings,images,zh){
  window.t=(key,vars={})=>(strings[key]??key).replace(/\{(\w+)\}/g,(token,k)=>vars[k]??token);
  window.mhCatalogLang=()=>zh?'zh':'en';
  dwCatalog={devices:Object.entries(images).map(([device,image])=>({device,image,params:[]}))};
  modules=[{id:'demo_light',adapter:'demo_light',name:zh?'模拟灯具':'Demo lights',installed:true,enabled:true}];
  enabledAdapters={zigbee:true,matter:true};
  for(const mod of modules)enabledAdapters[mod.adapter]=mod.enabled;
  function point(adapter,type,name,room,value,params){
    return {adapter,type,name,point_id:adapter+'.'+type,online:true,value,
      props:{name,room_name:room,params}};
  }
  const living=zh?'客厅':'Living room', bedroom=zh?'卧室':'Bedroom';
  pts=[
    point('demo_light','light',zh?'客厅灯':'Living room light',living,'on',{power:{value:true}}),
    point('matter','air-conditioner',zh?'卧室空调':'Bedroom AC',bedroom,'on',{power:{value:true},temperature:{value:24}}),
    point('zigbee','sensor_temp_humidity',zh?'温度传感器':'Temperature sensor',living,'22',{temperature:{value:22,access:'R'}})
  ];
  document.getElementById('filter-room').onchange=e=>onRoomFilterChange(e.target.value);
  document.getElementById('filter-type').onchange=e=>onTypeFilterChange(e.target.value);
  document.getElementById('q').oninput=e=>{query=e.target.value;renderOverview()};
  document.addEventListener('click',e=>{
    if(e.target.closest('#chips,.room-chips,#filter-room,#filter-type,#q'))return;
    e.stopPropagation();
    e.preventDefault();
  },true);
  renderToolbar();
  renderOverview();
}
function phone(){
  if(page==='camera')return `<div class="lens">ϟ　 ⌃　◎<div class="camera">${qr()}</div><button id="next">▣　login.tailscale.com</button><p>VIDEO　 PHOTO　 PORTRAIT</p><div class="shutter"></div></div>`;
  if(page==='peers')return `<div class="peers"><div class="connection"><i></i><div>${network}<small>Connected</small></div><b>◉</b></div>
    <div class="exit"><small>EXIT NODE</small>None ﹀</div><div class="find">⚲　 Search</div><h2>demo-user</h2>
    <div class="peer">phone<small>100.72.5.31</small></div><button class="peer" id="next">${host}<small>${ip}</small></button>
    <p class="remoteHint">${t('已添加。连接同一 Tailscale 网络后，在浏览器输入以下地址即可远程访问 MiniHub：','Device added. On the same tailnet, open this address in your browser to access MiniHub remotely:')}<br><b>${url}</b></p></div>`;
  if(!['connect','success','address','password','submit','done'].includes(page))return desktop();
  const auth=['connect','success'].includes(page);
  let body;
  if(auth){
    body=`<div class="identity">${dots}<b>tailscale</b><span>${account}　◉</span></div><div class="grant">`+
      (page==='connect'?`<h3>Connect device</h3>You are about to connect the device <b>${host}</b> to the <b>${network}</b> tailnet.
      <button id="next">Connect</button><small>▸　Device details</small><p>Not finding what you are looking for?<br><u>Try signing in with a different account</u></p>`:
      `<strong>✓</strong><h3>Login successful</h3>Your device <b>${host}</b> is logged in to the <b>${network}</b> tailnet.
      <p>If this is not what you meant to do, you can remove <u>the device</u> from your tailnet. If you need help, <u>contact support</u>.</p>
      You will be redirected to your console shortly.<br>You can safely <button id="next">close this</button> immediately.`)+'</div>';
  }else if(page==='address'){
    body=`<button id="next">↗　${url}</button><p id="error" role="alert"></p>`;
  }else if(page==='done'){
    body='<iframe id="mobileHub" title="MiniHub" sandbox="allow-scripts"></iframe>';
  }else{
    const filled=page==='submit';
    body=`<div class="signin"><span>中文</span><b>Sign in</b><p>Enter the admin password to open the console.</p>
      Username<div>demo</div>Password<button ${filled?'class="filled" disabled':'id="next" aria-label="Password"'}><span>Show</span>${filled?'••••••••':''}</button>
      <button class="submit" ${filled?'id="next"':'disabled'}>Submit</button></div>`;
  }
  return `<div class="browser">${page==='address'?'<input id="address" aria-label="URL" autocomplete="off" placeholder="URL">':`<div>🛡　${auth?'Tailscale':'MiniHub'}</div>`}↻　▣</div>
    <div class="webpage ${auth?'grantPage':page}">${body}</div><div class="tools">‹<span>⌂</span><b>Ai</b><span>▣</span>☰</div>`;
}
function render(){
  const [id,cn,en,hint,help]=route[index];
  page=id;
  const remoteMode=index>=route.length-remote.length||['camera','connect','success'].includes(page);
  const ready=['qr','connected'].includes(page);
  $('#title').textContent=`${index+1} / ${route.length}　`+(index<common.length?t('配置 Hub 的 Tailscale 连接','Configure Tailscale on the Hub'):index<route.length-remote.length?t('授权 Hub 加入私有网络','Authorize the Hub'):t('从手机远程访问 Hub','Access the Hub remotely'));
  $('progress').max=route.length;
  $('progress').value=index+1;
  $('#goal').textContent=t(cn,en);
  $('#instruction').textContent=t(hint,help);
  $('main').classList.toggle('remote',remoteMode);
  $('article').inert=ready||remoteMode;
  showHub();
  mobile.classList.toggle('ready',ready);
  mobile.tabIndex=ready?0:-1;
  mobile.setAttribute('role',ready?'button':'group');
  mobile.setAttribute('aria-label',t('手机','Phone'));
  mobile.onclick=ready?next:null;
  mobile.onkeydown=ready?e=>{if(['Enter',' '].includes(e.key)){e.preventDefault();next()}}:null;
  mobile.innerHTML=`<div class="handset ${!remoteMode||['appHome','webHome'].includes(page)?'desktop':''}">
    <div class="status">15:47　◈ ◇<span>▴ 5G　▰</span></div>${phone()}</div>`;
  if(page==='done'){
    const app=doc.querySelector('.app').cloneNode(true);
    app.querySelector('#view-config').remove();
    app.querySelector('#view-overview').hidden=false;
    app.querySelector('#page-title').textContent=words['title.overview'];
    app.querySelector('#content').replaceChildren();
    const args=JSON.stringify([words,consoleUI.images,zh]);
    const code=`${consoleUI.renderer}\n;(${mountOverview})(...${args});`;
    $('#mobileHub').srcdoc=`<!doctype html><style>${consoleUI.css}</style>${app.outerHTML}
      <script>${code.replace(/<\/script/gi,'<\\/script')}<\/script>`;
  }

  if($('#next'))$('#next').onclick=()=>{
    if(page==='address'){
      const value=$('#address').value.trim().replace(/^http:\/\//,'').replace(/\/$/,'');
      if(value&&value!==ip){$('#error').textContent=t('请输入 ','Enter ')+url;return}
    }
    next();
  };
  if(page==='address')$('#address').onkeydown=e=>{if(e.key==='Enter')$('#next').click()};
}
$('#reset').textContent='↻ '+t('重新开始','Restart');
$('#reset').onclick=reset;
$('footer').textContent=t('离线演示 · 地址和二维码均为示例，请勿输入真实凭据。','Offline simulation · Sample addresses and QR codes. Never enter real credentials.');
window.addEventListener('resize',frame);
if(window.frameElement?.classList.contains('tailscale-demo')){
  new ResizeObserver(()=>window.frameElement.style.height=`${Math.ceil(document.body.getBoundingClientRect().height)}px`).observe(document.body);
}
initHub();
reset();
