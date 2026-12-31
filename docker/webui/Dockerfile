FROM node:22-bookworm-slim

LABEL org.opencontainers.image.authors="Sukchan Lee <acetcom@gmail.com>" \
      org.opencontainers.image.vendor="Easy5GCore" \
      org.opencontainers.image.title="EasyCore-gOpen5GS" \
      org.opencontainers.image.source="https://github.com/Easy5GCore/EasyCore-gOpen5GS"

COPY webui /usr/src/easycore/webui

WORKDIR /usr/src/easycore/webui
RUN npm clean-install && \
    npm run build

CMD ["npm", "run", "start"]

EXPOSE 9999
