(()=>{
 const doc=document.documentElement, modes=[...document.querySelectorAll('[data-mode]')], theme=document.querySelector('#theme'), family=document.querySelector('#family'), head=document.querySelector('.header');
 const remember=(key,value)=>{try{localStorage.setItem(key,value)}catch{}};
 function urlState(k,v){try{const u=new URL(location.href);u.searchParams.set(k,v);history.replaceState(null,'',u)}catch{}}
 if(doc.dataset.direction==='paper' && document.getElementById('top')){
   const scenes=['bookmark','ink','catalogue'];
   let timer,revision=0;
   function schedule(){
     clearTimeout(timer);
     const token=++revision;
     doc.classList.remove('switching-art');
     if(document.hidden)return;
     const next=scenes[(scenes.indexOf(doc.dataset.scene)+1)%scenes.length];
     const mode=doc.classList.contains('illustrated')?'anime':'classic';
     const light=doc.classList.contains('night')?'night':'light';
     const image=new Image();
     image.src='art/'+(next==='bookmark'?mode+'-'+light+'.webp':next+'-'+mode+'.webp')+'?v=hd2';
     timer=setTimeout(async()=>{
       try{await image.decode()}catch{if(token===revision)schedule();return}
       if(token!==revision||document.hidden)return;
       const fade=matchMedia('(prefers-reduced-motion:no-preference)').matches;
       if(fade)doc.classList.add('switching-art');
       timer=setTimeout(()=>{
         doc.dataset.scene=next;
         schedule();
       },fade?400:0);
     },15000);
   }
   document.addEventListener('visibilitychange',schedule);
   document.addEventListener('click',e=>{if(e.target.closest('[data-mode],#theme'))schedule()});
   schedule();
 }
 function mode(set=false){const anime=doc.classList.contains('illustrated');modes.forEach(b=>b.setAttribute('aria-pressed',String(anime===(b.dataset.mode==='anime'))));if(set){const value=anime?'anime':'classic';remember('lexkey-mode',value);urlState('mode',value);}}
 function light(set=false){const night=doc.classList.contains('night');if(theme){theme.setAttribute('aria-label',night?'切换为日间主题':'切换为夜间主题');theme.setAttribute('aria-pressed',String(night));}if(set){const value=night?'night':'light';remember('l-series-theme',value);remember('lexkey-series-theme',value);urlState('theme',value);}}
 mode();light();modes.forEach(b=>b.addEventListener('click',()=>{doc.classList.toggle('illustrated',b.dataset.mode==='anime');mode(true);const stage=document.querySelector('.scene');if(stage&&b.dataset.mode==='anime'){stage.classList.remove('is-entering');void stage.offsetWidth;stage.classList.add('is-entering');stage.addEventListener('animationend',()=>stage.classList.remove('is-entering'),{once:true});}}));
 theme?.addEventListener('click',()=>{doc.classList.toggle('night');light(true);});
 if(family){family.addEventListener('keydown',e=>{if(e.key==='Escape'){family.open=false;family.querySelector('summary').focus();}});family.querySelectorAll('a').forEach(a=>a.addEventListener('click',()=>family.open=false));document.addEventListener('click',e=>{if(family.open&&!family.contains(e.target))family.open=false;});}
 const nav=[...document.querySelectorAll('#topnav a')];
 const update=()=>{const y=window.scrollY;head?.classList.toggle('is-scrolled',y>24);let target='#top', nearest=-Infinity;for(const a of nav){const el=document.querySelector(a.hash),y=el?.getBoundingClientRect().top;if(el&&y<=150&&y>nearest){nearest=y;target=a.hash;}}nav.forEach(a=>{if(a.hash===target)a.setAttribute('aria-current','page');else a.removeAttribute('aria-current');});};
 update();window.addEventListener('scroll',update,{passive:true});
 const back=document.querySelector('#back-home'); if(back){back.addEventListener('click',()=>{const u=new URL(back.href);u.searchParams.set('mode',doc.classList.contains('illustrated')?'anime':'classic');u.searchParams.set('theme',doc.classList.contains('night')?'night':'light');back.href=u.href;});}
})();
(() => {
"use strict";
const samples = [
{title:"会议确认",body:"收到，我会准时参加会议，并提前准备相关资料。",alias:"huiyi meeting",group:"工作"},
{title:"资料收件回复",body:"您好，资料已经收到，感谢您的配合。",alias:"huifu reply shoujian",group:"工作"},
{title:"日程提醒",body:"请在本周五前确认进度，如有问题请及时沟通。",alias:"richeng reminder",group:"日常"},
{title:"感谢回复",body:"感谢您的耐心等待，后续有进展我会及时同步。",alias:"ganxie thanks",group:"常用"}
];
const q=document.querySelector("#query"), results=document.querySelector("#results"), target=document.querySelector("#target"), status=document.querySelector("#demo-status"), reset=document.querySelector("#reset");
const count=document.querySelector("#match-count");
if(!q||!results||!target||!status||!reset||!count)return;
let matches=samples.slice(),selected=0;
function paint(){
 document.querySelector("#hint").textContent=status.textContent.startsWith("已填入") ? "填好啦！可以在下面接着写。" : !matches.length ? "没找到，换成「会议」试试？" : q.value ? "选中「"+matches[selected].title+"」了，按回车或点它就好。" : "试试输入 huiyi，我来帮你找。";
 document.querySelector(".guide i").className="anime pose "+(status.textContent.startsWith("已填入")?"wave":!matches.length?"searching":q.value?(selected%2?"files":"found"):"waiting");
 results.replaceChildren();
 results.dataset.count=String(matches.length);count.textContent=matches.length?matches.length+" 条匹配短语":"没有匹配短语";
 if(matches.length)q.setAttribute("aria-activedescendant","phrase-"+selected);else q.removeAttribute("aria-activedescendant");
 if(!matches.length){const p=document.createElement("p");p.className="empty";p.textContent="没有匹配短语，试试其他关键词。";results.append(p);return;}
 matches.forEach((item,i)=>{
  const b=document.createElement("button");b.type="button";b.className="result"+(i===selected?" selected":"");b.id="phrase-"+i;b.tabIndex=-1;b.setAttribute("role","option");b.setAttribute("aria-selected",String(i===selected));b.setAttribute("aria-label",item.title+"，"+item.body);
  const left=document.createElement("span"), title=document.createElement("strong"), body=document.createElement("small"),tag=document.createElement("span");
  title.textContent=item.title;body.textContent=item.body;tag.className="tag";tag.textContent=item.group;
  left.append(title,body);b.append(left,tag);b.addEventListener("click",()=>insert(i));results.append(b);
 });
}
function filter(){const term=q.value.trim().toLowerCase();matches=samples.filter(x=>[x.title,x.body,x.alias,x.group].join(" ").toLowerCase().includes(term));selected=0;status.textContent="";paint();}
function insert(i){const item=matches[i];if(!item)return;selected=i;const start=target.selectionStart??target.value.length,end=target.selectionEnd??start;target.setRangeText(item.body,start,end,"end");status.textContent="已填入 · "+item.title;paint();target.focus();}
q.addEventListener("input",filter);
document.querySelectorAll("[data-try-phrase]").forEach(link=>link.addEventListener("click",()=>{q.value=link.dataset.tryPhrase;filter();requestAnimationFrame(()=>q.focus({preventScroll:true}));}));
q.addEventListener("keydown",e=>{if(e.isComposing||e.keyCode===229||!matches.length)return;if(e.key==="ArrowDown"||e.key==="ArrowUp"){e.preventDefault();selected=(selected+(e.key==="ArrowDown"?1:-1)+matches.length)%matches.length;paint();}else if(e.key==="Enter"){e.preventDefault();insert(selected);}});
reset.addEventListener("click",()=>{q.value="";target.value="";filter();q.focus();});
paint();
})();
const day=document.querySelector('#day'),hour=document.querySelector('#hour');
if(day&&hour)day.onchange=hour.onchange=()=>document.querySelector('#notice').textContent='会议提醒：'+day.value+'下午'+hour.value+'点，线上见。';
