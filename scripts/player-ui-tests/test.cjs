const fs=require('fs'),path=require('path'),vm=require('node:vm'),assert=require('node:assert/strict');
const {JSDOM}=require('jsdom');
const base=path.resolve(__dirname,'../../composeApp/src/desktopMain/resources/player-ui');
const dom=new JSDOM(fs.readFileSync(path.join(base,'controls.html'),'utf8'),{runScripts:'outside-only',pretendToBeVisual:true,url:'https://cinema.test'});
const w=dom.window,messages=[];
w.chrome={webview:{postMessage:m=>messages.push(m)}};
w.matchMedia=()=>({matches:false,addEventListener(){},removeEventListener(){}});
w.ResizeObserver=class {observe(){}unobserve(){}disconnect(){}};
w.HTMLElement.prototype.scrollIntoView=function(){};
w.HTMLCanvasElement.prototype.getContext=function(){return null;};
try {
 for(const name of ['loading-indicator.js','party.js','controls.js','cinema-diagnostics.js','dual-subtitles.js','cinema-av-panel.js']) {
  try{vm.runInContext(fs.readFileSync(path.join(base,name),'utf8'),dom.getInternalVMContext(),{filename:name});console.log('Loaded '+name);}catch(e){console.error('FAILED '+name,e.stack);throw e;}
 }
 assert(messages.some(m=>m.type==='controlsReady'));
 w.playerControls({controlsVisible:false,title:'Dual QA'});
 assert(w.document.getElementById('playerRoot').classList.contains('chrome-hidden'));
 w.document.getElementById('playerRoot').dispatchEvent(new w.MouseEvent('pointermove',{bubbles:true}));
 assert(!w.document.getElementById('playerRoot').classList.contains('chrome-hidden'));
 assert(messages.some(m=>m.type==='keepChromeVisible'));
 assert(!messages.some(m=>m.type==='toggleChrome'));
 w.playerControls({controlsVisible:true,title:'Dual QA',addonSubtitleItems:[{index:0,display:'Addon English',language:'eng',isSelected:false}]});
 w.playerUpdate({duration:180,position:1,paused:true,secondarySupported:true,secondaryId:2,primarySubtitleId:1,secondaryText:'Malay\n中文 · العربية',secondaryPreferences:'{}',subtitleTracks:[{id:'1',codec:'subrip',label:'Primary'},{id:'2',codec:'subrip',label:'Malay'}]});
 const doc=w.document,caption=doc.querySelector('.secondary-caption');assert.equal(caption.textContent,'Malay\n中文 · العربية');assert.equal(caption.hidden,false);
 assert.equal(doc.getElementById('ccPrimary').getAttribute('aria-selected'),'true');
 doc.querySelector('[data-command="subtitles"]').click();
 const beforeNavigation=messages.length;
 doc.getElementById('ccSettings').click();assert(doc.querySelector('.cc-ready').classList.contains('cc-settings'));
 doc.getElementById('ccSecondary').click();assert.equal(doc.querySelector('.dual-panel').hidden,false);
 assert.equal(doc.getElementById('ccSecondary').getAttribute('aria-selected'),'true');
 assert.equal(messages.length,beforeNavigation,'Changing views must not change selected tracks or appearance');
 doc.getElementById('ccPrimary').focus();
 doc.getElementById('ccPrimary').dispatchEvent(new w.KeyboardEvent('keydown',{key:'ArrowRight',code:'ArrowRight',bubbles:true}));
 assert.equal(doc.activeElement.id,'ccSecondary');assert.equal(doc.getElementById('ccSecondary').tabIndex,0);
 assert.equal(doc.getElementById('ccPrimary').tabIndex,-1);
 doc.getElementById('ccTracks').click();
 assert.equal(doc.querySelectorAll('#dualTracks button')[1].disabled,true);
 doc.querySelectorAll('#dualTracks button')[0].click();assert(messages.some(m=>m.type==='secondarySubtitle'&&m.action==='select'&&m.value===-1));
 doc.querySelector('#dualAddons button').click();assert(messages.some(m=>m.type==='selectSecondaryAddonSubtitle'&&m.value===0));
 doc.getElementById('ccSettings').click();
 assert.equal(doc.querySelectorAll('.dual-options .cc-group').length,4);
 const size=doc.querySelector('[data-pref=size]');size.value=44;size.dispatchEvent(new w.Event('input'));size.dispatchEvent(new w.Event('change'));
 let escapedRangeKeys=0;doc.addEventListener('keydown',()=>escapedRangeKeys++);
 size.dispatchEvent(new w.KeyboardEvent('keydown',{code:'ArrowRight',key:'ArrowRight',bubbles:true}));assert.equal(escapedRangeKeys,0);
 assert(messages.some(m=>m.action==='preferences'&&JSON.parse(m.payload).size===44));
 doc.getElementById('ccPrimary').click();
 assert.equal(doc.querySelector('.dual-panel').hidden,true);
 doc.getElementById('ccSettings').click();
 doc.getElementById('subtitleFontRow').click();
 assert.equal(doc.getElementById('subtitleFontModal').dataset.modalState,'open');
 doc.dispatchEvent(new w.KeyboardEvent('keydown',{key:'Escape',code:'Escape',bubbles:true}));
 assert.equal(doc.getElementById('subtitleFontModal').dataset.modalState,'closed');
 assert.equal(doc.getElementById('subtitleModal').dataset.modalState,'open');
 assert.equal(doc.getElementById('subtitleModal').hidden,false);
 assert.equal(doc.getElementById('fontSizePlus').closest('details').querySelector('summary').textContent,'Text');
 assert.equal(doc.getElementById('subtitleDelayValue').closest('details').querySelector('summary').textContent,'Timing & synchronization');
 doc.getElementById('fontSizePlus').click();assert(messages.some(m=>m.type==='subtitleFontSizeDelta'&&m.value===2));
 doc.getElementById('ccSecondary').click();
 const font=doc.querySelector('[data-pref=font]');font.focus();
 w.playerUpdate({duration:180,position:4.5,paused:true,secondarySupported:true,secondaryId:2,primarySubtitleId:1,secondaryText:'',subtitleTracks:[]});assert.equal(caption.hidden,true);
 assert.equal(doc.activeElement,font,'Periodic playback updates must preserve settings focus');
 w.playerUpdate({secondarySupported:true,secondaryId:2,secondaryText:'<img src=x onerror=alert(1)>',subtitleTracks:[]});assert.equal(caption.querySelector('img'),null);
 w.playerUpdate({secondarySupported:true,secondaryId:99,secondaryExternalLabel:'custom-es.srt',subtitleTracks:[]});
 assert.equal(doc.getElementById('ccSelection').textContent,'custom-es.srt');
 doc.querySelector('.cc-close').click();
 doc.dispatchEvent(new w.KeyboardEvent('keydown',{key:'?',code:'Slash',shiftKey:true,bubbles:true}));
 assert.equal(doc.getElementById('cinemaDiagnostics').hidden,false);
 doc.dispatchEvent(new w.KeyboardEvent('keydown',{key:'?',code:'Slash',shiftKey:true,bubbles:true}));
 assert.equal(doc.getElementById('cinemaDiagnostics').hidden,true);
 const beforeRepeat=messages.length;
 doc.dispatchEvent(new w.KeyboardEvent('keydown',{key:'?',code:'Slash',shiftKey:true,repeat:true,bubbles:true}));
 assert(!messages.slice(beforeRepeat).some(m=>m.type==='setPlaybackSpeed'));

 w.playerUpdate({secondarySupported:true,avSupported:true,brightness:0,contrast:0,saturation:0,gamma:0,deband:true,toneMapping:'bt.2390',audioDelayMs:0,avStatus:''});
 const avBtn=doc.getElementById('cinemaAvButton');
 const avPanel=doc.getElementById('cinemaAvPanel');
 assert(avBtn&&avBtn.hidden===false,'AV header button should become visible when avSupported is true');
 avBtn.click();
 assert.equal(avPanel.hidden,false);

 const brightnessSlider=avPanel.querySelector('input[type="range"][data-av="brightness"]');
 const beforeAvInput=messages.length;
 brightnessSlider.value='15';
 brightnessSlider.dispatchEvent(new w.Event('input',{bubbles:true}));
 assert(messages.slice(beforeAvInput).some(m=>m.type==='cinemaAv'&&m.action==='brightness'&&m.value===15));

 let docSawArrow=false;
 const arrowSpy=e=>{if(e.code==='ArrowRight'&&e.target===brightnessSlider)docSawArrow=true;};
 doc.addEventListener('keydown',arrowSpy);
 const beforeRangeKey=messages.length;
 brightnessSlider.dispatchEvent(new w.KeyboardEvent('keydown',{key:'ArrowRight',code:'ArrowRight',bubbles:true}));
 doc.removeEventListener('keydown',arrowSpy);
 assert.equal(docSawArrow,false,'Range ArrowRight should not bubble to document');
 assert(!messages.slice(beforeRangeKey).some(m=>m.type==='seek'||m.type==='seekRelative'));

 const beforeShot=messages.length;
 doc.getElementById('cinemaAvScreenshot').click();
 assert(messages.slice(beforeShot).some(m=>m.type==='cinemaAv'&&m.action==='screenshot'));
 assert.equal(doc.getElementById('cinemaAvStatus').textContent,'Saving screenshot...');
 w.playerUpdate({secondarySupported:true,avSupported:true,avStatus:'Old stale status',avStatusSeq:0});
 assert.equal(doc.getElementById('cinemaAvStatus').textContent,'Saving screenshot...','Old avStatusSeq must not clobber pending screenshot status');
 w.playerUpdate({secondarySupported:true,avSupported:true,avStatus:'Saved screenshot: shot.png',avStatusSeq:1});
 assert.equal(doc.getElementById('cinemaAvStatus').textContent,'Saved screenshot: shot.png');

 const closeBtn=doc.getElementById('cinemaAvClose');
 closeBtn.focus();
 const beforeSpaceKeyup=messages.length;
 closeBtn.dispatchEvent(new w.KeyboardEvent('keyup',{key:' ',code:'Space',bubbles:true}));
 assert(!messages.slice(beforeSpaceKeyup).some(m=>m.type==='setPlaybackStateQuiet'),'Space keyup on AV panel button must not toggle playback');

 brightnessSlider.focus();
 const beforeSliderShortcut=messages.length;
 brightnessSlider.dispatchEvent(new w.KeyboardEvent('keydown',{key:'k',code:'KeyK',bubbles:true}));
 brightnessSlider.dispatchEvent(new w.KeyboardEvent('keydown',{key:'m',code:'KeyM',bubbles:true}));
 assert(!messages.slice(beforeSliderShortcut).some(m=>m.type==='setPlaybackStateQuiet'||m.type==='mute'),'Shortcut keys on AV slider must not trigger player actions');

 const audioProfileSel=avPanel.querySelector('select[data-av="audioProfile"]');
 const shaderSel=avPanel.querySelector('select[data-av="shaderPreset"]');
 const beforeModes=messages.length;
 audioProfileSel.value='night';
 audioProfileSel.dispatchEvent(new w.Event('change',{bubbles:true}));
 shaderSel.value='anime';
 shaderSel.dispatchEvent(new w.Event('change',{bubbles:true}));
 assert(messages.slice(beforeModes).some(m=>m.type==='cinemaAv'&&m.action==='audioProfile'&&m.payload==='night'));
 assert(messages.slice(beforeModes).some(m=>m.type==='cinemaAv'&&m.action==='shaderPreset'&&m.payload==='anime'));

 const beforeTools=messages.length;
 doc.getElementById('cinemaAvFrameBack').click();
 doc.getElementById('cinemaAvFrameForward').click();
 doc.getElementById('cinemaAvAbLoop').click();
 assert(messages.slice(beforeTools).some(m=>m.type==='cinemaAv'&&m.action==='frameBackStep'));
 assert(messages.slice(beforeTools).some(m=>m.type==='cinemaAv'&&m.action==='frameStep'));
 assert(messages.slice(beforeTools).some(m=>m.type==='cinemaAv'&&m.action==='abLoop'));

 w.playerUpdate({secondarySupported:true,avSupported:true,abLoopA:'65',abLoopB:'no'});
 assert.equal(doc.getElementById('cinemaAvAbLoop').textContent,'Set B (A: 1:05)');
 w.playerUpdate({secondarySupported:true,avSupported:true,abLoopA:'65',abLoopB:'100'});
 assert.equal(doc.getElementById('cinemaAvAbLoop').textContent,'Clear A-B (1:05-1:40)');

 doc.dispatchEvent(new w.KeyboardEvent('keydown',{key:'Escape',code:'Escape',bubbles:true}));
 assert.equal(avPanel.hidden,true);
 doc.dispatchEvent(new w.KeyboardEvent('keydown',{key:'v',code:'KeyV',altKey:true,bubbles:true}));
 assert.equal(avPanel.hidden,false);
 doc.dispatchEvent(new w.KeyboardEvent('keydown',{key:'v',code:'KeyV',altKey:true,bubbles:true}));
 assert.equal(avPanel.hidden,true);

 const beforeFrameKeys=messages.length;
 doc.dispatchEvent(new w.KeyboardEvent('keydown',{key:'.',code:'Period',bubbles:true}));
 doc.dispatchEvent(new w.KeyboardEvent('keydown',{key:',',code:'Comma',bubbles:true}));
 doc.dispatchEvent(new w.KeyboardEvent('keydown',{key:'L',code:'KeyL',shiftKey:true,bubbles:true}));
 assert(messages.slice(beforeFrameKeys).some(m=>m.type==='cinemaAv'&&m.action==='frameStep'));
 assert(messages.slice(beforeFrameKeys).some(m=>m.type==='cinemaAv'&&m.action==='frameBackStep'));
 assert(messages.slice(beforeFrameKeys).some(m=>m.type==='cinemaAv'&&m.action==='abLoop'));

 const beforeRepeatAb=messages.length;
 doc.dispatchEvent(new w.KeyboardEvent('keydown',{key:'L',code:'KeyL',shiftKey:true,repeat:true,bubbles:true}));
 assert(!messages.slice(beforeRepeatAb).some(m=>m.type==='cinemaAv'&&m.action==='abLoop'),'Shift+L repeat must not toggle A-B loop');

 doc.dispatchEvent(new w.KeyboardEvent('keydown',{key:'v',code:'KeyV',altKey:true,bubbles:true}));
 assert.equal(avPanel.hidden,false);
 doc.dispatchEvent(new w.KeyboardEvent('keydown',{key:'q',code:'KeyQ',bubbles:true}));
 doc.getElementById('cinemaAvClose').click();
 assert.equal(avPanel.hidden,true);

 doc.dispatchEvent(new w.KeyboardEvent('keydown',{key:'v',code:'KeyV',altKey:true,bubbles:true}));
 assert.equal(avPanel.hidden,false);
 w.playerControls({
  playbackErrorMessage:'Stream failed',hasNextFallbackStream:true,showSources:true,
  sourceGroups:[{addonName:'Test',streams:[{label:'Alt Stream',playable:true}]}]
 });
 assert.equal(avPanel.hidden,true,'Playback error must hide open AV panel');
 const retryNextBtn=doc.getElementById('playbackErrorRetryNext');
 const errSourcesBtn=doc.getElementById('playbackErrorSources');
 assert.equal(retryNextBtn.hidden,false);
 assert.equal(errSourcesBtn.hidden,false);
 const beforeTryNext=messages.length;
 retryNextBtn.click();
 assert(messages.slice(beforeTryNext).some(m=>m.type==='tryNextStream'&&m.value===0));
 errSourcesBtn.click();
 const srcModal=doc.getElementById('sourceModal');
 assert.equal(srcModal.dataset.modalState,'open');
 const firstSourceBtn=srcModal.querySelector('button');
 if(firstSourceBtn){
  firstSourceBtn.focus();
  doc.dispatchEvent(new w.KeyboardEvent('keydown',{key:'ArrowDown',code:'ArrowDown',bubbles:true}));
 }
 console.log('PASS: full player startup, secondary text/clear, primary exclusion, addon dispatch, appearance save, AV panel, tryNextStream and HTML injection checks.');
} finally {dom.window.close();}

