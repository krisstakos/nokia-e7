FROM python:3.12-alpine
COPY tileproxy.py /tileproxy.py
ENV PORT=8088 CACHE_DIR=/cache PYTHONDONTWRITEBYTECODE=1
EXPOSE 8088
VOLUME /cache
ENTRYPOINT ["python3", "-I", "/tileproxy.py"]
