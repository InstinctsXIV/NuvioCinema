const {test}=require('node:test'),assert=require('node:assert/strict');
const {defaults,normalize,captionStyle,textTrack}=require('../composeApp/src/desktopMain/resources/player-ui/dual-subtitles.js');
test('missing and corrupt saved preferences restore usable defaults',()=>{
  for(const input of [undefined,null,'broken',{}, {size:NaN,x:Infinity,y:'oops',opacity:null}]) assert.deepEqual(normalize(input),defaults);
});
test('position, font size, opacity and outline stay inside safe bounds',()=>{
  const s=normalize({x:-200,y:999,width:200,size:999,opacity:-5,outline:80,shadow:-1});
  assert.deepEqual([s.x,s.y,s.width,s.size,s.opacity,s.outline,s.shadow],[0,100,94,64,0,5,0]);
});
test('style settings reject CSS injection and unsupported fonts',()=>{
  const s=normalize({font:'url(https://secret.invalid)',color:'red;display:none',background:'#123456',alignment:'evil',bold:'false'});
  assert.equal(s.font,'sans');assert.equal(s.color,defaults.color);assert.equal(s.background,'#123456');assert.equal(s.alignment,'center');assert.equal(s.bold,false);
  assert(!JSON.stringify(captionStyle(s)).includes('secret.invalid'));
});
test('appearance round trips independently from selection and per-video timing',()=>{
  const s=normalize({x:24,y:82,color:'#aabbcc',font:'serif',bold:true,italic:true,spacing:1.5});
  assert.deepEqual(normalize(JSON.parse(JSON.stringify(s))),s);
  assert(!Object.hasOwn(s,'delay'));assert(!Object.hasOwn(s,'trackId'));
});
test('image subtitle formats are excluded from secondary text choices',()=>{
  for(const codec of ['hdmv_pgs_subtitle','dvd_subtitle','dvb_subtitle','xsub','dvb_teletext']) assert.equal(textTrack({codec}),false);
  for(const codec of ['subrip','webvtt','ass','ssa','mov_text']) assert.equal(textTrack({codec}),true);
});
test('position transforms keep the top and bottom anchors inward and preserve line breaks',()=>{
  const top=captionStyle({x:0,y:0,opacity:0}),bottom=captionStyle({x:100,y:100,opacity:100,bold:true,shadow:0});
  assert.equal(top.top,'3%');assert.equal(top.left,'3%');assert.equal(top.transform,'translate(-0%, -0%)');
  assert.equal(bottom.top,'97%');assert.equal(bottom.left,'97%');assert.equal(bottom.transform,'translate(-100%, -100%)');
  assert.equal(bottom.fontWeight,'700');assert.equal(bottom.textShadow,'none');assert.match(bottom.backgroundColor,/,1\)$/);
});

