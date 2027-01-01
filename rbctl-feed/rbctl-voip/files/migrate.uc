// SPDX-License-Identifier: GPL-2.0-or-later
import * as uci from 'uci';
import * as fs from 'fs';
let cur=uci.cursor(ARGV[0] || '/etc/config'), all=cur.get_all('voip'), changed=false;
// Existing account policy wins; otherwise the lowest numbered port wins.
for (let port in ['0','1']) for (let id,l in all) {
	if (l['.type']!='line' || l.port!=port || !l.account) continue;
	let a=all[l.account];
	if (a?.['.type']!='account') continue;
	for (let k in ['incoming','digitmap','interdigit_timeout','interdigit_long_timeout','alert_info','require_registration']) {
		if (l[k]==null) continue;
		if (a[k]==null) {
			if (!cur.set('voip',l.account,k,l[k])) die('voip: migration set failed\n');
			a[k]=l[k];
		} else if (sprintf('%J',a[k])!=sprintf('%J',l[k])) warn(`voip: conflicting line ${k} on port ${port}; keeping account value\n`);
		if (!cur.delete('voip',id,k)) die('voip: migration delete failed\n');
		changed=true;
	}
}
// The old shipped default was an explicit playout_clock 'timer'. Move it to
// 'auto' (board clock with timer fallback) once; a later explicit choice stays.
let board=all?.board;
if (board?.['.type']=='board' && board.clock_migrated==null) {
	if (board.playout_clock=='timer') {
		warn('voip: playout_clock timer replaced by auto (board clock, timer fallback); set timer again to keep it\n');
		if (!cur.set('voip','board','playout_clock','auto')) die('voip: migration set failed\n');
	}
	if (!cur.set('voip','board','clock_migrated','1')) die('voip: migration set failed\n');
	changed=true;
}
// Take the board link from board.json when the config has no device yet.
if (board?.['.type']=='board' && board.device==null) {
	let f=fs.open('/etc/board.json'), bj=f ? json(f.read('all')) : null;
	f?.close();
	let link=bj?.rbctl;
	if (type(link?.device)=='string') {
		if (!cur.set('voip','board','device',link.device)) die('voip: migration set failed\n');
		if (link.vid!=null && !cur.set('voip','board','vid',`${link.vid}`)) die('voip: migration set failed\n');
		changed=true;
	}
}
if (changed && !cur.commit('voip')) die('voip: migration commit failed\n');
