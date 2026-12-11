// The Apps page: lists the apps in shellix-repo from its apps.json, and copies commands
(function(){
  var REPO = 'https://shellix-repo.jasjudge.com';
  var list = document.getElementById('apps'), count = document.getElementById('count');

  function copy(button, text){
    function done(){ button.classList.add('done'); var t = button.textContent; button.textContent = 'Copied';
      setTimeout(function(){ button.classList.remove('done'); button.textContent = t; }, 1600); }
    if (navigator.clipboard) navigator.clipboard.writeText(text).then(done, function(){});
  }
  document.addEventListener('click', function(e){
    var b = e.target.closest('.copy'); if (!b) return;
    var from = b.getAttribute('data-copy-from');
    copy(b, from ? document.getElementById(from).textContent : b.getAttribute('data-copy'));
  });

  // A command: the address may wrap anywhere, the parts after " | " stay on one line (never breaking inside "--")
  function setCmd(id, text){
    var code = document.getElementById(id); code.textContent = '';
    text.split(' | ').forEach(function(part, i){
      if (i) code.appendChild(document.createTextNode(' | '));
      var s = document.createElement('span'); s.className = i ? 'nb' : 'wrap'; s.textContent = part; code.appendChild(s);
    });
  }
  setCmd('install', document.getElementById('install').textContent);
  setCmd('remove', document.getElementById('remove').textContent);

  function el(tag, cls, text){ var e = document.createElement(tag); if (cls) e.className = cls; if (text != null) e.textContent = text; return e; }

  fetch(REPO + '/apps.json', {cache: 'no-cache'}).then(function(r){ if (!r.ok) throw r; return r.json(); }).then(function(data){
    list.textContent = '';
    if (data.add_link) document.getElementById('add').href = data.add_link;
    if (data.install) setCmd('install', data.install);
    if (data.remove) setCmd('remove', data.remove);
    var apps = data.apps || [];
    count.textContent = apps.length ? '(' + apps.length + ')' : '';
    if (!apps.length) { list.appendChild(el('li', 'muted', 'No apps yet.')); return; }
    apps.forEach(function(a){
      var li = el('li', 'app'), head = el('div', 'app-head'), h = el('h3');
      if (/^https:\/\//.test(a.url || '')) { var link = el('a', null, a.name); link.href = a.url; h.appendChild(link); }
      else h.textContent = a.name;
      var b = el('button', 'copy', 'Copy apk add'); b.type = 'button'; b.setAttribute('data-copy', 'apk add ' + a.name);
      b.setAttribute('aria-label', 'Copy apk add ' + a.name);
      head.appendChild(h); head.appendChild(el('span', 'ver', a.version)); head.appendChild(b);
      li.appendChild(head); li.appendChild(el('p', null, a.description));
      list.appendChild(li);
    });
  }).catch(function(){
    list.textContent = '';
    var li = el('li', 'muted', 'The list didn’t load. See it on '), a = el('a', null, 'shellix-repo.jasjudge.com');
    a.href = REPO + '/'; li.appendChild(a); li.appendChild(document.createTextNode('.')); list.appendChild(li);
  });
})();
