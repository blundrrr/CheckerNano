const crypto=require('crypto'),fs=require('fs');
const L=fs.readFileSync('/tmp/t2.out','utf8').split('\n'),g=k=>Buffer.from((L.find(l=>l.startsWith(k+' '))||'').split(' ')[1],'hex');
const sk=g('SK'),pk=g('PK'),msg=g('MSG'),sig=g('SIG');
const priv=crypto.createPrivateKey({key:Buffer.concat([Buffer.from('302e020100300506032b657004220420','hex'),sk]),format:'der',type:'pkcs8'});
const pub=crypto.createPublicKey(priv).export({format:'der',type:'spki'}).subarray(-32);
console.log('pubkey matches node:',pub.equals(pk));
console.log('signature identical to node:',crypto.sign(null,msg,priv).equals(sig));
const big=Buffer.alloc(1232);for(let i=0;i<1232;i++)big[i]=i&255;
console.log('1232-byte signature identical:',crypto.sign(null,big,priv).equals(g('SIGBIG')));
// Optional: check that the desktop decoder accepts a frame produced by C.
// Set CHECKER_DESKTOP to the desktop app directory to enable it.
if(process.env.CHECKER_DESKTOP){
  const {Decoder}=require(require('path').resolve(process.env.CHECKER_DESKTOP,'lib/protocol.js'));
  let ok=false;new Decoder((t,p)=>{ok=t===1&&p.length===33&&p.subarray(0,32).equals(pk)}).push(g('HELLOFRAME'));
  console.log('C frame decodes in JS:',ok);
}
