#!/bin/bash
# generate.sh <work directory>: makes the certificates and the signed files again. The private keys
# stay in the work directory: they are not kept here.
set -e
out=$(cd "$(dirname "$0")" && pwd); cd "$1"
ca="-addext basicConstraints=critical,CA:TRUE -addext keyUsage=critical,keyCertSign,digitalSignature"
make() {  # name, subject, issuer, extensions
  openssl genrsa -out $1.key 2048 2>/dev/null
  if [ "$3" = self ]; then openssl req -x509 -new -key $1.key -subj "/CN=$2" -days 36500 $4 -outform der -out $1.der
  else openssl req -x509 -new -key $1.key -subj "/CN=$2" -days 36500 $4 -CA $3.pem -CAkey $3.key -outform der -out $1.der; fi
  openssl x509 -inform der -in $1.der -out $1.pem
}
make root "AnyAndroid test recovery root" self "$ca"
make inter "AnyAndroid test recovery intermediate" root "$ca"
make signer "AnyAndroid test recovery signer" inter "-addext basicConstraints=CA:FALSE"
make endpoint "AnyAndroid test recovery endpoint" inter "-addext basicConstraints=CA:FALSE"
b64() { base64 -w0 "$1"; }
files() {  # serial, suffix
  printf '<certificate>\n  <metadata>\n    <serial>%s</serial>\n  </metadata>\n  <intermediates>\n    <cert>%s</cert>\n  </intermediates>\n  <endpoints>\n    <cert>%s</cert>\n  </endpoints>\n</certificate>\n' \
    "$1" "$(b64 inter.der)" "$(b64 endpoint.der)" > cert$2.xml
  openssl dgst -sha256 -sign signer.key -out value$2.bin cert$2.xml
  printf '<signature>\n  <intermediates>\n    <cert>%s</cert>\n  </intermediates>\n  <certificate>%s</certificate>\n  <value>%s</value>\n</signature>\n' \
    "$(b64 inter.der)" "$(b64 signer.der)" "$(b64 value$2.bin)" > sig$2.xml
}
files 7 ""
files 6 -old
cp root.der cert.xml sig.xml cert-old.xml sig-old.xml "$out/"
