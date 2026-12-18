# SaveSync hub. Build: docker build -t savesync-hub hub
# Run:   docker run -d --name savesync-hub -p 8484:8484 -e SAVESYNC_TOKEN=change-me \
#          --user "$(id -u):$(id -g)" -v "$PWD/data:/data" savesync-hub
# (mkdir -p data first, and run as your own user, so the save files in data/saves are yours to edit.)
FROM python:3.12-slim
WORKDIR /app
COPY hub.py /app/hub.py
VOLUME /data
EXPOSE 8484
# The token comes from the SAVESYNC_TOKEN environment variable; the hub refuses to start without one.
ENTRYPOINT ["python3", "/app/hub.py", "--root", "/data", "--host", "0.0.0.0", "--port", "8484"]
