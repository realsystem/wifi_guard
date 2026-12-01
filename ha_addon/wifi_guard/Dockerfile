ARG BUILD_FROM=python:3.12-alpine
FROM ${BUILD_FROM}

# no .pyc files written, no stdout buffering; the Raspberry Pi running this has little memory to spare
ENV PYTHONDONTWRITEBYTECODE=1 PYTHONUNBUFFERED=1
WORKDIR /app
RUN apk add --no-cache tzdata
COPY requirements.txt .
RUN pip install --no-cache-dir -r requirements.txt
COPY receiver.py .
CMD ["python", "-u", "/app/receiver.py"]
