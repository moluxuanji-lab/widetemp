/* Keep the user's current controls and detector elements mounted during passive
   telemetry updates. A changing number must not close an open selector, move
   focus, interrupt scrolling or replace somebody's half-typed text. */
'use strict';
function updateChildren(parent,template){
 const wanted=Array.from(template.childNodes);
 for(let i=0;i<wanted.length;i++){
  const fresh=wanted[i],old=parent.childNodes[i];
  if(!old){parent.append(fresh.cloneNode(true));continue}
  if(old.nodeType!==fresh.nodeType||old.nodeName!==fresh.nodeName||(old.id||fresh.id)&&old.id!==fresh.id){
   parent.replaceChild(fresh.cloneNode(true),old);continue;
  }
  if(old.nodeType===Node.TEXT_NODE){if(old.data!==fresh.data)old.data=fresh.data;continue}
  if(old.nodeType!==Node.ELEMENT_NODE)continue;
  for(const attr of Array.from(old.attributes)){
   if(attr.name!=='style'&&attr.name!=='data-last-valid'&&!fresh.hasAttribute(attr.name))old.removeAttribute(attr.name);
  }
  for(const attr of fresh.attributes){
   if(attr.name==='value'&&old===document.activeElement)continue;
   if(old.getAttribute(attr.name)!==attr.value)old.setAttribute(attr.name,attr.value);
  }
  if(!['INPUT','TEXTAREA'].includes(old.tagName))updateChildren(old,fresh);
 }
 while(parent.childNodes.length>wanted.length)parent.removeChild(parent.lastChild);
}
function updateLiveView(){
 const main=$('content'),page=current(),t=document.createElement('template');
 t.innerHTML=screens[page]();updateChildren(main,t.content);
 main.classList.toggle('qt-scroll',main.scrollHeight>main.clientHeight+1);
 if(page==='modbus')scheduleFit();
}
