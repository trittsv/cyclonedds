# syntax=docker/dockerfile:1

# Image with the QNX SDP 8.0 for building Cyclone DDS and running the tests in
# QEMU, see README.md. It contains the SDP and its license: never make it public.

FROM ubuntu:22.04 AS sdp

RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates curl

# The credentials are secrets instead of build arguments, because the latter can
# be read from the image. The QNX servers time out regularly, hence the retries.
RUN --mount=type=secret,id=qnx_user --mount=type=secret,id=qnx_password <<'EOT'
#!/bin/bash
set -eu -o pipefail
curl_qnx() { curl -fsSL --connect-timeout 60 --retry 5 --retry-delay 10 --retry-connrefused "$@"; }
curl_qnx --cookie-jar /tmp/cookies -o /dev/null \
  --form-string "userlogin=$(cat /run/secrets/qnx_user)" \
  --form-string "password=$(cat /run/secrets/qnx_password)" \
  https://www.qnx.com/account/login.html
curl_qnx --cookie /tmp/cookies -o /tmp/qnx-setup.run \
  https://www.qnx.com/download/download/79441/qnx-setup-2.0.4-202501021438-linux.run
rm /tmp/cookies
# Without a valid login the download is a web page
if [ "$(head -c 2 /tmp/qnx-setup.run)" != '#!' ]; then
  echo 'Downloading the QNX Software Center failed, check the myQNX user and password' >&2
  exit 1
fi
chmod +x /tmp/qnx-setup.run
/tmp/qnx-setup.run force-override disable-auto-start agree-to-license-terms /root/qnx
rm /tmp/qnx-setup.run
EOT

RUN --mount=type=secret,id=qnx_user --mount=type=secret,id=qnx_password --mount=type=secret,id=qnx_license_key <<'EOT'
#!/bin/bash
set -eu -o pipefail
qsc() {
  for delay in 20 60 120 0; do
    /root/qnx/qnxsoftwarecenter/qnxsoftwarecenter_clt \
      -myqnx.user="$(cat /run/secrets/qnx_user)" \
      -myqnx.password="$(cat /run/secrets/qnx_password)" "$@" && return 0
    sleep "$delay"
  done
  return 1
}
qsc -syncLicenseKeys -addLicenseKey "$(cat /run/secrets/qnx_license_key)"
qsc -cleanInstall -mirrorBaseline qnx800 -installBaseline com.qnx.qnx800 -destination /root/qnx800
EOT

FROM ubuntu:22.04

RUN apt-get update && apt-get install -y --no-install-recommends \
    binutils \
    bridge-utils \
    build-essential \
    ca-certificates \
    cmake \
    git \
    net-tools \
    openssh-client \
    qemu-system-x86 \
    qemu-utils \
  && rm -rf /var/lib/apt/lists/*

COPY --from=sdp /root/qnx800 /root/qnx800
# Only the license, the directory can also contain the login
COPY --from=sdp /root/.qnx/license /root/.qnx/license
