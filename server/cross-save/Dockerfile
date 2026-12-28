# golang:1.27.2-alpine
FROM golang@sha256:f92b6ef800e499660581efdabdf25d9d817a9d124eaf900924f0504e7e27e12d AS build
WORKDIR /src
COPY go.mod *.go ./
RUN CGO_ENABLED=0 GOTOOLCHAIN=local go build -trimpath -ldflags="-s -w" -o /out/cross-save . && mkdir /out/data

FROM scratch
COPY --from=build /out/cross-save /cross-save
# nobody:users of Unraid, so that the files in appdata belong to whom Unraid expects
COPY --from=build --chown=99:100 /out/data /data
USER 99:100
VOLUME /data
EXPOSE 8787
HEALTHCHECK --interval=60s --timeout=5s CMD ["/cross-save", "health"]
ENTRYPOINT ["/cross-save"]
