# build context = firmware/ (see docker-compose.yml)
FROM python:3.12-slim
WORKDIR /app
COPY tools/rofstool.py tools/fpsxpack.py tools/e32decomp.py /app/tools/
COPY webeditor/server.py webeditor/e7hid.py webeditor/components.py webeditor/importer.py webeditor/lockscreen.py webeditor/preinstall.py webeditor/sysaprestart.py webeditor/tweaks.py /app/
COPY webeditor/static/ /app/static/
COPY webeditor/assets/ /app/assets/
ENV WORKSPACE=/workspace FIRMWARE_DIR=/firmware TOOLS_DIR=/app/tools \
    SECUISTYLE_SRC=/secuistyle/src SECUISTYLE_BUILD=/secuistyle/build \
    PYTHONUNBUFFERED=1 PYTHONDONTWRITEBYTECODE=1
EXPOSE 8626
USER 1000:1000
CMD ["python3", "/app/server.py", "--host", "0.0.0.0", "--port", "8626"]
