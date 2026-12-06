#!/bin/sh
# Make the lab's certificates: a CA of its own, the board's server
# certificate (for https://192.168.4.1/) and one client certificate per name.
#
#   tls/make-certs.sh <folder> [client ...]
#   tls/make-certs.sh ~/.secrets/lab-tls sticks3 cores3 corep4x
#
# The folder holds private keys: keep it outside this repo, mode 700. A CA
# that is already there is kept, so you can add clients later. Keys are EC
# P-256. The CA lasts 10 years; the server and client certificates 800 days
# (Apple trusts a server certificate for at most 825 days).
set -eu
DIR="${1:?usage: tls/make-certs.sh <folder> [client ...]}"
shift
mkdir -p "$DIR"
chmod 700 "$DIR"
cd "$DIR"
umask 077

key() { openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "$1" 2>/dev/null; }

if [ ! -f ca.key ]; then
  key ca.key
  openssl req -x509 -new -key ca.key -sha256 -days 3650 -subj "/CN=cores3-lab CA" \
    -addext "basicConstraints=critical,CA:TRUE,pathlen:0" \
    -addext "keyUsage=critical,keyCertSign,cRLSign" -out ca.pem
  echo "made the CA: $DIR/ca.pem"
fi

# The board's server certificate, for the lab address.
key server.key
openssl req -new -key server.key -subj "/CN=192.168.4.1" -out server.csr
cat > server.ext <<EXT
basicConstraints=critical,CA:FALSE
keyUsage=critical,digitalSignature
extendedKeyUsage=serverAuth
subjectAltName=IP:192.168.4.1
EXT
openssl x509 -req -in server.csr -CA ca.pem -CAkey ca.key -CAcreateserial -sha256 -days 800 \
  -extfile server.ext -out server.pem 2>/dev/null
rm -f server.csr server.ext
echo "made the server certificate: $DIR/server.pem"

for name in "$@"; do
  key "client-$name.key"
  openssl req -new -key "client-$name.key" -subj "/CN=$name" -out "client-$name.csr"
  printf 'basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=clientAuth\n' > client.ext
  openssl x509 -req -in "client-$name.csr" -CA ca.pem -CAkey ca.key -CAcreateserial -sha256 \
    -days 800 -extfile client.ext -out "client-$name.pem" 2>/dev/null
  rm -f "client-$name.csr" client.ext
  echo "made a client certificate: $DIR/client-$name.pem"
done
chmod 644 ca.pem server.pem client-*.pem 2>/dev/null || true
