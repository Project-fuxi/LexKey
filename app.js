(()=>{
const buttons=document.querySelectorAll('[data-mode]');
const url=new URL(location.href);
let mode=url.searchParams.get('mode');
if(!mode)try{mode=localStorage.getItem('lexkey-mode')}catch{}
function show(value){
 const anime=value==='anime';
 document.documentElement.classList.toggle('illustrated',anime);
 buttons.forEach(b=>b.setAttribute('aria-pressed',String(anime===(b.dataset.mode==='anime'))));
}
show(mode);
buttons.forEach(b=>b.onclick=()=>{
 show(b.dataset.mode);
 try{localStorage.setItem('lexkey-mode',b.dataset.mode)}catch{}
 try{const u=new URL(location.href);u.searchParams.set('mode',b.dataset.mode);history.replaceState(null,'',u)}catch{}
});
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
if(!q||!results||!target||!status||!reset)return;
let matches=samples.slice(),selected=0;
function paint(){
 document.querySelector("#hint").textContent=status.textContent ? "填好啦！可以在下面接着写。" : !matches.length ? "没找到，换成「会议」试试？" : q.value ? "选中「"+matches[selected].title+"」了，按回车或点它就好。" : "试试输入 huiyi，我来帮你找。";
 document.querySelector(".guide i").className="anime pose "+(status.textContent?"wave":!matches.length?"searching":q.value?(selected%2?"files":"found"):"waiting");
 results.replaceChildren();
 if(!matches.length){const p=document.createElement("p");p.className="empty";p.textContent="没有匹配短语，试试其他关键词。";results.append(p);return;}
 matches.forEach((item,i)=>{
  const b=document.createElement("button");b.type="button";b.className="result"+(i===selected?" selected":"");b.setAttribute("aria-label","填入 "+item.title);
  const left=document.createElement("span"), title=document.createElement("strong"), body=document.createElement("small"),tag=document.createElement("span");
  title.textContent=item.title;body.textContent=item.body;tag.className="tag";tag.textContent=item.group;
  left.append(title,body);b.append(left,tag);b.addEventListener("click",()=>insert(i));results.append(b);
 });
}
function filter(){const term=q.value.trim().toLowerCase();matches=samples.filter(x=>[x.title,x.body,x.alias,x.group].join(" ").toLowerCase().includes(term));selected=0;status.textContent="";paint();}
function insert(i){const item=matches[i];if(!item)return;selected=i;const start=target.selectionStart??target.value.length,end=target.selectionEnd??start;target.setRangeText(item.body,start,end,"end");status.textContent="已填入 · "+item.title;paint();target.focus();}
q.addEventListener("input",filter);
q.addEventListener("keydown",e=>{if(e.isComposing||!matches.length)return;if(e.key==="ArrowDown"||e.key==="ArrowUp"){e.preventDefault();selected=(selected+(e.key==="ArrowDown"?1:-1)+matches.length)%matches.length;paint();}else if(e.key==="Enter"){e.preventDefault();insert(selected);}});
reset.addEventListener("click",()=>{q.value="";target.value="";filter();q.focus();});
paint();
})();
const day=document.querySelector('#day'),hour=document.querySelector('#hour');
day.onchange=hour.onchange=()=>document.querySelector('#notice').textContent='会议提醒：'+day.value+'下午'+hour.value+'点，线上见。';
