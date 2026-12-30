/* Choose the saved appearance before painting. No network, only visual preferences. */
(()=>{
 const u=new URL(location.href), saved=k=>{try{return localStorage.getItem(k)}catch{return null}};
 document.documentElement.dataset.direction=u.searchParams.get('design')==='index'?'index':'paper';
 const scene=u.searchParams.get('scene');
 document.documentElement.dataset.scene=['ink','catalogue'].includes(scene)?scene:'bookmark';
 const mode=u.searchParams.get('mode')||saved('lexkey-mode')||'classic';
 const theme=u.searchParams.get('theme')||saved('l-series-theme')||saved('lexkey-series-theme')||'night';
 document.documentElement.classList.toggle('illustrated',mode==='anime');
 document.documentElement.classList.toggle('night',theme!=='light');
})();