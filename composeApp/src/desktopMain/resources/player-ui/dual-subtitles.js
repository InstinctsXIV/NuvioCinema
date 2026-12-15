/* Secondary text subtitles. MPV owns decoding/timing; this layer owns independent appearance. */
(function (root) {
  'use strict';
  const defaults = Object.freeze({size:32,x:50,y:4,width:88,font:'sans',color:'#ffe6a7',
    background:'#000000',opacity:30,outline:2,outlineColor:'#000000',shadow:2,
    bold:false,italic:false,alignment:'center',lineHeight:125,spacing:0});
  const fonts = Object.freeze({sans:'"Nuvio JetBrains Sans", "Segoe UI", sans-serif',
    serif:'Georgia, "Times New Roman", serif',mono:'Consolas, monospace'});
  function normalize(input={}) {
    if (!input || typeof input!=='object') input={};
    const out={...defaults};
    const ranges={size:[12,64],x:[0,100],y:[0,100],width:[30,94],opacity:[0,100],outline:[0,5],shadow:[0,8],lineHeight:[100,180],spacing:[-1,5]};
    for(const [key,[min,max]] of Object.entries(ranges)) {
      const n=Number(input[key]);
      if(input[key]!==null && input[key]!=='' && Number.isFinite(n)) out[key]=Math.min(max,Math.max(min,n));
    }
    for(const key of ['color','background','outlineColor']) if(/^#[0-9a-f]{6}$/i.test(input[key]||'')) out[key]=input[key];
    for(const key of ['bold','italic']) out[key]=input[key]===true;
    if(Object.hasOwn(fonts,input.font)) out.font=input.font;
    if(['left','center','right'].includes(input.alignment)) out.alignment=input.alignment;
    return out;
  }
  function textTrack(track) {
    return track && !['hdmv_pgs_subtitle','dvd_subtitle','dvb_subtitle','xsub','dvb_teletext'].includes(track.codec);
  }
  function captionStyle(input) {
    const s=normalize(input), rgb=s.background.slice(1).match(/../g).map(n=>parseInt(n,16));
    return {fontFamily:fonts[s.font],fontSize:`max(12px, ${s.size/7.2}vh)`,fontWeight:s.bold?'700':'400',
      fontStyle:s.italic?'italic':'normal',color:s.color,backgroundColor:`rgba(${rgb.join(',')},${s.opacity/100})`,
      webkitTextStroke:`${s.outline}px ${s.outlineColor}`,paintOrder:'stroke fill',
      textShadow:s.shadow?`0 ${s.shadow}px ${s.shadow*2}px rgba(0,0,0,.95)`:'none',
      lineHeight:String(s.lineHeight/100),letterSpacing:`${s.spacing}px`,textAlign:s.alignment,
      left:`${3+s.x*.94}%`,top:`${3+s.y*.94}%`,transform:`translate(-${s.x}%, -${s.y}%)`,maxWidth:`${s.width}vw`};
  }
  const api={defaults,normalize,textTrack,captionStyle};
  if(typeof module==='object' && module.exports) module.exports=api;
  if(!root.document) return;
  const doc=root.document, modal=doc.getElementById('subtitleModal');
  if(!modal) return;
  let appearance=normalize(), restoredPreferences=null, supported=false, opened=false, preview=false;
  let latest={secondaryId:-1,primarySubtitleId:-1,secondaryText:'',secondaryExternalLabel:'',secondaryDelayMs:0,subtitleTracks:[]};
  let addons=[], trackSignature='', addonSignature='', dirty=false, selectedSecondaryAddonIndex=null;
  let prevSecondaryId=-1, pendingAddonSelection=false;
  let lane='primary', view='tracks', primaryGrouped=false;
  const post=(action,value=0,payload='')=>root.chrome?.webview?.postMessage({type:'secondarySubtitle',action,value,payload});
  const emit=(type,value=0)=>root.chrome?.webview?.postMessage({type,value});
  const panel=doc.createElement('section');panel.className='dual-panel';panel.hidden=true;
  panel.setAttribute('aria-label','Secondary subtitles');
  panel.innerHTML=`
    <div class="dual-grid"><div class="dual-sources"><h3>Available tracks</h3><div id="dualTracks" class="track-list"></div>
    <button type="button" class="panel-button" id="dualImport">Open subtitle file…</button>
    <details class="cc-group dual-addon-group"><summary>Add-on subtitles</summary><div class="cc-group-body"><button type="button" class="panel-button" id="dualFetch">Fetch / refresh subtitles</button><div id="dualAddons" class="track-list"></div>
    <p class="dual-help">SRT, VTT and ASS/SSA text supported. Secondary ignores original typesetting. Image subtitles remain available as Primary.</p>
    </div></details><p id="dualStatus" role="status" class="dual-status"></p></div>
    <div class="dual-options"><div id="dualPreview" class="dual-preview">Your secondary subtitles will look like this.</div>
    <label class="dual-check"><input id="dualPositionPreview" type="checkbox"> Preview position over video</label>
    <div class="dual-presets"><button type="button" class="panel-button" data-position="4">Top</button><button type="button" class="panel-button" data-position="50">Center</button><button type="button" class="panel-button" data-position="82">Above Primary</button></div>
    <div id="dualAppearance"></div>
    <h3>Timing for this video</h3><label class="dual-field"><span>Delay (ms) · positive = later</span><input id="dualDelay" type="number" min="-60000" max="60000" step="100" value="0"></label>
    <button type="button" class="panel-button" id="dualDelayReset">Reset delay</button>
    <button type="button" class="panel-button" id="dualReset">Reset secondary appearance</button>
    <p class="dual-help">Appearance is saved on this PC. Track selection and delay reset for each video. Primary timing and automatic sync stay in the Primary panel.</p>
    </div></div>`;
  const parent=modal.querySelector('.track-panel'); parent.appendChild(panel);
  // Keep native range-key editing; the shared player otherwise uses arrows to move focus.
  for (const type of ['keydown','keyup']) panel.addEventListener(type,event=>{
    if(event.target.matches('input[type="range"]') && /^(Arrow|Home$|End$|Page|Space$)/.test(event.code)) event.stopPropagation();
  });
  const shell=doc.createElement('header');shell.className='cc-shell';shell.hidden=true;
  shell.innerHTML='<div class="cc-header"><div><span class="cc-kicker">CAPTIONS</span><h2>Subtitles</h2></div><button type="button" class="cc-close" aria-label="Close subtitles">×</button></div><div class="cc-lanes" role="tablist" aria-label="Subtitle track"><button type="button" id="ccPrimary" role="tab" aria-selected="true" aria-controls="ccPrimaryContent" tabindex="0">Primary</button><button type="button" id="ccSecondary" role="tab" aria-selected="false" aria-controls="ccSecondaryContent" tabindex="-1">Secondary</button></div><div class="cc-navigation"><div class="cc-views" role="tablist" aria-label="Subtitle controls"><button type="button" id="ccTracks" role="tab" aria-selected="true" tabindex="0">Tracks</button><button type="button" id="ccSettings" role="tab" aria-selected="false" tabindex="-1">Settings</button></div><span class="cc-selection" id="ccSelection"></span></div>';
  parent.insertBefore(shell,parent.firstChild);
  const primaryContent=parent.querySelector('.subtitle-rails');primaryContent.id='ccPrimaryContent';primaryContent.setAttribute('role','tabpanel');primaryContent.setAttribute('aria-labelledby','ccPrimary');
  panel.id='ccSecondaryContent';panel.setAttribute('role','tabpanel');panel.setAttribute('aria-labelledby','ccSecondary');
  shell.querySelector('.cc-close').addEventListener('click',()=>closePlayerModal(true));
  function tabs(container,ids,select) {
    const items=ids.map(id=>doc.getElementById(id));
    items.forEach((button,i)=>button.addEventListener('click',()=>select(i)));
    container.addEventListener('keydown',e=>{
      if(!['ArrowLeft','ArrowRight','Home','End'].includes(e.key))return;
      const index=items.indexOf(doc.activeElement);if(index<0)return;
      e.preventDefault();e.stopPropagation();
      const next=e.key==='Home'?0:e.key==='End'?items.length-1:(index+(e.key==='ArrowRight'?1:items.length-1))%items.length;
      select(next);items[next].focus();
    });
  }
  tabs(shell.querySelector('.cc-lanes'),['ccPrimary','ccSecondary'],i=>{lane=i?'secondary':'primary';navigate(true);});
  tabs(shell.querySelector('.cc-views'),['ccTracks','ccSettings'],i=>{view=i?'settings':'tracks';navigate(true);});
  function group(title,nodes,open=false) {
    const details=doc.createElement('details');details.className='cc-group';details.open=open;
    const summary=doc.createElement('summary');summary.textContent=title;details.appendChild(summary);
    const body=doc.createElement('div');body.className='cc-group-body';nodes.filter(Boolean).forEach(n=>body.appendChild(n));details.appendChild(body);return details;
  }
  function groupPrimary() {
    if(primaryGrouped)return;primaryGrouped=true;
    const custom=doc.getElementById('customSubtitleStyleControls');
    const take=ids=>ids.map(id=>doc.getElementById(id)?.closest('.style-section'));
    const text=take(['subtitleFontRow','fontSizeValue','boldToggle','subtitleColorSwatches','textOpacityValue']);
    const position=take(['bottomOffsetValue']);
    const effects=Array.from(custom.children).filter(n=>!text.includes(n)&&!position.includes(n));
    custom.append(group('Text',text,true),group('Position',position,true),group('Background & effects',effects));
    const timing=take(['subtitleDelayValue','autoSyncStatus']);
    custom.appendChild(group('Timing & synchronization',timing));
    doc.getElementById('subtitleStyleReset').closest('.style-section').classList.add('cc-reset-row');
  }
  function navigate(refreshSettings=false) {
    opened=lane==='secondary';panel.hidden=!opened;parent.classList.toggle('cc-secondary',opened);parent.classList.toggle('cc-settings',view==='settings');
    parent.classList.toggle('cc-tracks',view==='tracks');
    for(const [id,active] of [['ccPrimary',!opened],['ccSecondary',opened],['ccTracks',view==='tracks'],['ccSettings',view==='settings']]) {
      const b=doc.getElementById(id);b.setAttribute('aria-selected',String(active));b.tabIndex=active?0:-1;
    }
    for(const id of ['ccTracks','ccSettings'])doc.getElementById(id).setAttribute('aria-controls',opened?'ccSecondaryContent':'ccPrimaryContent');
    if(!opened || view!=='settings'){preview=false;doc.getElementById('dualPositionPreview').checked=false;}
    if(refreshSettings && view==='settings'&&!opened)renderSubtitleStylePanel();
    if(opened)renderSources();
    const id=opened?latest.secondaryId:latest.primarySubtitleId;
    const selected=(latest.subtitleTracks||[]).find(t=>Number(t.id)===id);
    const externalLabel=opened&&id>=0&&!selected?(latest.secondaryExternalLabel||'External subtitle'):'';
    doc.getElementById('ccSelection').textContent=selected?String(selected.label||selected.language||'Track selected'):(externalLabel||'Off');
    renderCaption();

  }
  const overlay=doc.createElement('div');overlay.className='secondary-caption';overlay.dir='auto';overlay.hidden=true;
  overlay.setAttribute('aria-live','off'); doc.getElementById('playerRoot')?.appendChild(overlay);
  if(!overlay.parentNode) doc.body.appendChild(overlay);
  const $=id=>doc.getElementById(id);
  const save=()=>{dirty=true;post('preferences',0,JSON.stringify(appearance));applyAppearance();};
  function applyAppearance() {
    Object.assign(overlay.style,captionStyle(appearance));
    const ps=captionStyle(appearance);for(const key of ['left','top','transform','maxWidth']) delete ps[key];
    ps.fontSize=`${Math.round(appearance.size*.6)}px`;Object.assign($('dualPreview').style,ps);
    panel.querySelectorAll('[data-pref]').forEach(input=>{
      const key=input.dataset.pref;
      if(input.type==='checkbox') input.checked=appearance[key];else input.value=appearance[key];
      const output=panel.querySelector(`[data-value="${key}"]`);if(output)output.textContent=appearance[key]+(input.dataset.unit||'');
    });
    renderCaption();
  }
  const fields=[['size','Font size',12,64,1,''],['x','Horizontal position',0,100,1,'%'],['y','Vertical position · top → bottom',0,100,1,'%'],
    ['width','Maximum line width',30,94,1,'%'],['opacity','Background opacity',0,100,5,'%'],['outline','Outline width',0,5,.5,'px'],
    ['shadow','Shadow size',0,8,1,'px'],['lineHeight','Line spacing',100,180,5,'%'],['spacing','Letter spacing',-1,5,.5,'px']];
  for(const [key,label,min,max,step,unit] of fields) {
    const row=doc.createElement('label');row.className='dual-field';
    const copy=doc.createElement('span');copy.textContent=label+' ';
    const output=doc.createElement('output');output.dataset.value=key;copy.appendChild(output);row.appendChild(copy);
    const input=doc.createElement('input');input.type='range';input.min=min;input.max=max;input.step=step;input.dataset.pref=key;input.dataset.unit=unit;
    input.addEventListener('input',()=>{appearance=normalize({...appearance,[key]:Number(input.value)});applyAppearance();});
    input.addEventListener('change',save);row.appendChild(input);$('dualAppearance').appendChild(row);
  }
  for(const [key,label,values] of [['font','Font',{sans:'Sans serif',serif:'Serif',mono:'Monospace'}],['alignment','Text alignment',{left:'Left',center:'Center',right:'Right'}]]) {
    const row=doc.createElement('label');row.className='dual-field';const copy=doc.createElement('span');copy.textContent=label;row.appendChild(copy);
    const select=doc.createElement('select');select.dataset.pref=key;
    for(const [value,text] of Object.entries(values)){const o=doc.createElement('option');o.value=value;o.textContent=text;select.appendChild(o);}
    select.addEventListener('change',()=>{appearance=normalize({...appearance,[key]:select.value});save();});row.appendChild(select);$('dualAppearance').appendChild(row);
  }
  for(const [key,label] of [['color','Text color'],['background','Background color'],['outlineColor','Outline color'],['bold','Bold'],['italic','Italic']]) {
    const row=doc.createElement('label');row.className='dual-field';const copy=doc.createElement('span');copy.textContent=label;row.appendChild(copy);
    const input=doc.createElement('input');input.type=['bold','italic'].includes(key)?'checkbox':'color';input.dataset.pref=key;
    input.addEventListener('change',()=>{appearance=normalize({...appearance,[key]:input.type==='checkbox'?input.checked:input.value});save();});
    row.appendChild(input);$('dualAppearance').appendChild(row);
  }
  function renderCaption() {
    const text=preview && opened && view==='settings' && !modal.hidden ? 'Secondary subtitle position preview' : String(latest.secondaryText||'');
    overlay.textContent=text;overlay.hidden=!supported || (!preview && latest.secondaryId<0) || !text;
  }
  $('dualPositionPreview').addEventListener('change',()=>{preview=$('dualPositionPreview').checked;renderCaption();});
  $('dualImport').addEventListener('click',()=>{selectedSecondaryAddonIndex=null;pendingAddonSelection=false;emit('importSecondarySubtitle');});
  $('dualFetch').addEventListener('click',()=>emit('fetchAddonSubtitles'));
  $('dualReset').addEventListener('click',()=>{appearance=normalize();save();});
  $('dualDelay').addEventListener('change',()=>{
    const value=Number($('dualDelay').value);post('delay',Number.isFinite(value)?Math.max(-60000,Math.min(60000,value)):0);
  });
  $('dualDelayReset').addEventListener('click',()=>post('delay',0));
  panel.querySelectorAll('[data-position]').forEach(b=>b.addEventListener('click',()=>{appearance=normalize({...appearance,x:50,y:Number(b.dataset.position)});save();}));
  function sourceButton(list,text,selected,disabled,click) {
    const b=doc.createElement('button');b.type='button';b.className='track-row'+(selected?' selected':'');b.textContent=text;b.disabled=disabled;
    b.setAttribute('aria-pressed',String(selected));b.addEventListener('click',click);list.appendChild(b);
  }
  function renderSources() {
    const tracks=Array.isArray(latest.subtitleTracks)?latest.subtitleTracks:[];
    const signature=JSON.stringify([tracks,latest.secondaryId,latest.primarySubtitleId]);
    if(signature!==trackSignature){trackSignature=signature;$('dualTracks').textContent='';
      sourceButton($('dualTracks'),'Off',latest.secondaryId<0,false,()=>{selectedSecondaryAddonIndex=null;pendingAddonSelection=false;post('select',-1);});
      tracks.forEach(t=>{const primary=Number(t.id)===latest.primarySubtitleId, supportedText=textTrack(t);
        sourceButton($('dualTracks'),String(t.label||t.language||'Subtitle')+(primary?' · Primary':!supportedText?' · image subtitle':''),Number(t.id)===latest.secondaryId,primary||!supportedText,()=>{selectedSecondaryAddonIndex=null;pendingAddonSelection=false;post('select',Number(t.id));});
      });
    }
    const sig=JSON.stringify([addons,selectedSecondaryAddonIndex,latest.secondaryId,pendingAddonSelection]);
    if(sig!==addonSignature){addonSignature=sig;$('dualAddons').textContent='';
      addons.forEach(a=>sourceButton($('dualAddons'),String(a.display||a.languageLabel||a.language||'Subtitle')+(a.addonName?' · '+a.addonName:''),selectedSecondaryAddonIndex===a.index&&(latest.secondaryId>=0||pendingAddonSelection),Boolean(a.isSelected),()=>{selectedSecondaryAddonIndex=a.index;pendingAddonSelection=true;emit('selectSecondaryAddonSubtitle',a.index);}));
      if(!addons.length) $('dualAddons').textContent='Fetch add-on subtitles, or open a local subtitle file.';
    }
    $('dualStatus').textContent=latest.secondaryError|| (latest.secondaryId>=0?'Secondary track active.':'Secondary subtitles are off.');
  }
  const playerUpdate=root.playerUpdate;
  root.playerUpdate=function(update){
    playerUpdate(update);
    if(update.secondarySupported){supported=true;shell.hidden=false;parent.classList.add('cc-ready');groupPrimary();latest={...latest,...update};
      const nextSecId=Number.isFinite(Number(update.secondaryId))?Number(update.secondaryId):latest.secondaryId;
      const secError=typeof update.secondaryError==='string'?update.secondaryError:'';
      if(secError){pendingAddonSelection=false;selectedSecondaryAddonIndex=null;}
      else if(nextSecId>=0){pendingAddonSelection=false;}
      else if(prevSecondaryId>=0&&nextSecId<0){selectedSecondaryAddonIndex=null;}
      else if(!pendingAddonSelection&&nextSecId<0){selectedSecondaryAddonIndex=null;}
      prevSecondaryId=nextSecId;
      if(!dirty && typeof update.secondaryPreferences==='string' && update.secondaryPreferences!==restoredPreferences) {
        restoredPreferences=update.secondaryPreferences;try{appearance=normalize(JSON.parse(update.secondaryPreferences||'{}'));}catch{appearance=normalize();}applyAppearance();
      }
      navigate();
      if(doc.activeElement!==$('dualDelay')) $('dualDelay').value=latest.secondaryDelayMs||0;
    }
  };
  const playerControls=root.playerControls;
  root.playerControls=function(next){playerControls(next);if(Array.isArray(next.addonSubtitleItems))addons=next.addonSubtitleItems;if(supported)navigate(true);};
  // Preview text must never leak into playback when the modal closes via Escape/outside click.
  new MutationObserver(()=>{if(modal.hidden){preview=false;$('dualPositionPreview').checked=false;renderCaption();}}).observe(modal,{attributes:true,attributeFilter:['hidden']});
  const options=panel.querySelector('.dual-options');
  const pref=key=>panel.querySelector('[data-pref="'+key+'"]')?.closest('.dual-field');
  const position=group('Position',[$('dualPositionPreview').closest('label'),panel.querySelector('.dual-presets'),...['x','y','width'].map(pref)],true);
  const text=group('Text',['size','font','alignment','bold','italic','color'].map(pref),true);
  const effects=group('Background & effects',['background','opacity','outline','outlineColor','shadow','lineHeight','spacing'].map(pref));
  const timing=group('Timing',[$('dualDelay').closest('label'),$('dualDelayReset')]);
  options.querySelectorAll('h3,.dual-help').forEach(n=>n.remove());
  $('dualAppearance').remove();
  const settingsGrid=doc.createElement('div');settingsGrid.className='cc-settings-grid';settingsGrid.append(text,position,effects,timing);
  options.append(settingsGrid,$('dualReset'));
  applyAppearance();
})(typeof window==='object'?window:globalThis);
