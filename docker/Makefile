UID := `id -u`
GID := `id -g`
UNAME := `id -un`
GNAME := `id -gn`
NAME ?= ubuntu-guitar-env-${UNAME}
HOMEDIR := /home/${UNAME}
SSHPORT :=
PASSWORD :=

PROJNAME := Guitar
PROJHOME := `realpath ../../${PROJNAME}`

#---

SSHD =
COMMAND =
EXPOSE_SSH =

ifeq (${SSHPORT},)
else
	EXPOSE_SSH = -p ${SSHPORT}:${SSHPORT}
endif

ifeq (${PASSWORD},)
	COMMAND = sleep
else
	COMMAND = sshd
	SSHD = -p ${SSHPORT}:${SSHPORT} -e SSHPORT=${SSHPORT}
endif

#---

main:
	@echo "  $ make build             build container"
	@echo
	@echo "daemon mode:"
	@echo
	@echo "  $ make up                start container"
	@echo "  $ make down              stop container"
	@echo "  $ make sh                login container"
	@echo
	@echo "single mode:"
	@echo
	@echo "  $ make guitar-deb        build guitar deb package"
	@echo "  $ make guitar-appimage   build guitar appimage"

clean: down
	make run RUN="make clean"

guitar-deb:
	make run RUN="make deb"

guitar-appimage:
	make run RUN="make appimage"

guitar-doxy:
	make run RUN="make doxy"

build:
	cd DockerBuildFiles && docker buildx build . --build-arg UNAME=${UNAME} --build-arg GNAME=${GNAME} --build-arg UID=${UID} --build-arg GID=${GID} --build-arg HOMEDIR=${HOMEDIR} -t ${NAME}

build-force:
	cd DockerBuildFiles && docker buildx build . --build-arg UNAME=${UNAME} --build-arg GNAME=${GNAME} --build-arg UID=${UID} --build-arg GID=${GID} --build-arg HOMEDIR=${HOMEDIR} -t ${NAME} --no-cache

up: home home/.bashrc home/.profile 
	echo ${UNAME}:${PASSWORD} >./home/.password
	echo CONTAINER_NAME=${NAME} >./home/.container.sh
	docker run --device /dev/fuse --privileged --name ${NAME} -d ${EXPOSE_SSH} -v ${PROJHOME}:/${PROJNAME} -v ./home:${HOMEDIR} -e UNAME=${UNAME} -e GNAME=${GNAME} -e UID=${UID} -e GID=${GID} -e HOMEDIR=${HOMEDIR} -e CONTAINER_NAME=${NAME} -e COMMAND=${COMMAND} ${SSHD} ${NAME}

run: down home home/.bashrc home/.profile 
	echo ${RUN} >home/run.sh
	echo CONTAINER_NAME=${NAME} >./home/.container.sh
	docker run --device /dev/fuse --privileged --name ${NAME} --rm -v ${PROJHOME}:/${PROJNAME} -v ./home:${HOMEDIR} -e UNAME=${UNAME} -e GNAME=${GNAME} -e UID=${UID} -e GID=${GID} -e HOMEDIR=${HOMEDIR} -e CONTAINER_NAME=${NAME} -e COMMAND=run ${NAME}
	
home:
	-mkdir home

home/.bashrc:
	cp DockerBuildFiles/_bashrc ./home/.bashrc

home/.profile:
	cp DockerBuildFiles/_profile ./home/.profile

down:
	-docker kill ${NAME}
	-docker rm ${NAME}

sh:
	docker exec -it ${NAME} /usr/bin/su ${UNAME}

root:
	docker exec -it ${NAME} /bin/bash

ssh:
	ssh -XC localhost -p ${SSHPORT}

