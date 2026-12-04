FROM python:3.13-slim AS builder
ENV PYTHONDONTWRITEBYTECODE=1 \
    PIP_NO_CACHE_DIR=1 \
    PIP_DISABLE_PIP_VERSION_CHECK=1
RUN pip install --no-cache-dir --prefix=/install 'gunicorn>=23,<27'

FROM python:3.13-slim
ENV HOME=/tmp \
    PSBOX_ECONOMY_DB=/data/economy.sqlite \
    PYTHONDONTWRITEBYTECODE=1 \
    PYTHONUNBUFFERED=1 \
    PIP_NO_CACHE_DIR=1
COPY --from=builder /install /usr/local
WORKDIR /app
COPY economy.py catalog.json ./
USER 10001:10001
CMD ["sh", "-ec", "python economy.py && exec gunicorn --bind 0.0.0.0:8000 --workers 1 --worker-class gthread --threads 4 --preload --max-requests 2000 --max-requests-jitter 200 --timeout 30 --keep-alive 5 --worker-tmp-dir /tmp economy:application"]
